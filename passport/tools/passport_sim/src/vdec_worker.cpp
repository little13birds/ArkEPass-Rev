#include "vdec_worker.h"

#include <utility>

VdecWorker::VdecWorker() = default;

VdecWorker::~VdecWorker()
{
    stop();
}

void VdecWorker::start()
{
    if (running_.exchange(true)) return;
    worker_ = std::thread(&VdecWorker::run_loop, this);
}

void VdecWorker::stop()
{
    if (!running_.exchange(false)) return;
    cv_.notify_all();
    if (worker_.joinable()) worker_.join();
    std::lock_guard<std::mutex> lock(mu_);
    queue_.clear();
}

void VdecWorker::enqueue(const sim_vdec_req_hdr_t &hdr,
                         const uint8_t *ctrl, size_t ctrl_len,
                         const uint8_t *nal, size_t nal_len)
{
    if (!running_.load(std::memory_order_acquire)) return;
    if (hdr.session_id < min_session_.load(std::memory_order_acquire)) {
        if (on_done) on_done(hdr.session_id, hdr.seq, 1u);
        return;
    }
    Job job;
    job.hdr = hdr;
    if (ctrl && ctrl_len) job.ctrl.assign(ctrl, ctrl + ctrl_len);
    if (nal && nal_len) job.nal.assign(nal, nal + nal_len);

    {
        std::lock_guard<std::mutex> lock(mu_);
        queue_.push_back(std::move(job));
    }
    cv_.notify_one();
}

void VdecWorker::reset(uint32_t new_session_id)
{
    min_session_.store(new_session_id, std::memory_order_release);
    std::lock_guard<std::mutex> lock(mu_);
    /* Drop any queued jobs belonging to earlier sessions immediately */
    while (!queue_.empty()) {
        const Job &front = queue_.front();
        if (!front.is_reset && front.hdr.session_id < new_session_id) {
            if (on_done) on_done(front.hdr.session_id, front.hdr.seq, 1u);
            queue_.pop_front();
        } else {
            break;
        }
    }
    Job rj;
    rj.is_reset = true;
    rj.reset_session_id = new_session_id;
    queue_.push_back(std::move(rj));
    cv_.notify_one();
}

void VdecWorker::run_loop()
{
    while (running_.load(std::memory_order_acquire)) {
        Job job;
        {
            std::unique_lock<std::mutex> lock(mu_);
            cv_.wait(lock, [&] { return !running_.load(std::memory_order_acquire) || !queue_.empty(); });
            if (!running_.load(std::memory_order_acquire) && queue_.empty()) break;
            if (queue_.empty()) continue;
            job = std::move(queue_.front());
            queue_.pop_front();
        }

        if (job.is_reset) {
            dec_.reset(job.reset_session_id);
            continue;
        }

        if (job.hdr.session_id < min_session_.load(std::memory_order_acquire)) {
            if (on_done) on_done(job.hdr.session_id, job.hdr.seq, 1u);
            continue;
        }

        int rc = dec_.decode_request(
            job.hdr, job.ctrl.data(), job.ctrl.size(), job.nal.data(), job.nal.size(),
            [&](uint32_t sid, uint32_t slot, uint32_t w, uint32_t h, uint32_t bpl,
                const uint8_t *nv12, size_t len) {
                if (sid >= min_session_.load(std::memory_order_acquire) && on_frame)
                    on_frame(sid, slot, w, h, bpl, nv12, len);
            });
        if (on_done)
            on_done(job.hdr.session_id, job.hdr.seq, rc == 0 ? 0u : 1u);
    }
}
