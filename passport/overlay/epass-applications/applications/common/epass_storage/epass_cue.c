#define _POSIX_C_SOURCE 200809L
#include "epass_cue.h"
#include "epass_storage.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <dirent.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <iconv.h>
#endif

uint32_t epass_cue_ms(uint32_t frame)
{
    return (uint32_t)(((uint64_t)frame*1000+37)/75);
}

static bool is_utf8(const unsigned char *s)
{
    while (*s) {
        unsigned n, cp;
        if (*s < 0x80) { ++s; continue; }
        if (*s>=0xc2 && *s<=0xdf) {n=1;cp=*s & 31;}
        else if (*s>=0xe0 && *s<=0xef) {n=2;cp=*s & 15;}
        else if (*s>=0xf0 && *s<=0xf4) {n=3;cp=*s & 7;}
        else return false;
        ++s;
        for (unsigned i=0;i<n;i++) {
            if ((*s & 0xc0)!=0x80) return false;
            cp=(cp<<6)|(*s++ & 63);
        }
        if ((n==2 && cp<0x800) || (n==3 && cp<0x10000) ||
            cp>0x10ffff || (cp>=0xd800 && cp<=0xdfff)) return false;
    }
    return true;
}

static char *decode(char *raw,size_t len)
{
    if (is_utf8((unsigned char *)raw)) return strdup(raw);
    char *utf8=malloc(len*4+1);
    if (!utf8) return NULL;
#ifdef _WIN32
    unsigned pages[]={54936,932};
    for (unsigned i=0;i<2;i++) {
        int n=MultiByteToWideChar(pages[i],MB_ERR_INVALID_CHARS,raw,(int)len,NULL,0);
        if (!n) continue;
        wchar_t *wide=malloc((size_t)n*sizeof *wide);
        if (!wide) break;
        int got=MultiByteToWideChar(pages[i],MB_ERR_INVALID_CHARS,raw,(int)len,wide,n);
        int bytes=got ? WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,wide,n,utf8,(int)(len*4),NULL,NULL) : 0;
        free(wide);
        if (bytes>0) {utf8[bytes]=0; return utf8;}
    }
#else
    const char *enc[]={"GB18030","SHIFT_JIS"};
    for (unsigned i=0;i<2;i++) {
        iconv_t cd=iconv_open("UTF-8",enc[i]);
        if (cd==(iconv_t)-1) continue;
        char *src=raw,*dst=utf8;
        size_t left=len,room=len*4;
        size_t rc=iconv(cd,&src,&left,&dst,&room);
        iconv_close(cd);
        if (rc!=(size_t)-1 && !left) {*dst=0;return utf8;}
    }
#endif
    free(utf8);
    return NULL;
}

static bool value(const char *s,char *out,size_t cap)
{
    while (isspace((unsigned char)*s)) ++s;
    const char *end;
    if (*s=='"') { ++s; end=strchr(s,'"'); if (!end) return false; }
    else {end=s+strlen(s);while (end>s && isspace((unsigned char)end[-1])) --end;}
    size_t n=(size_t)(end-s);
    if (!n || n>=cap) return false;
    memcpy(out,s,n);out[n]=0;
    return true;
}

static bool safe_file(const char *s)
{
    /* CUE packages are local to their directory. */
    return *s && strcmp(s,".") && strcmp(s,"..") && !strpbrk(s,"/\\:");
}

bool epass_cue_read(const char *path,epass_cue_t *cue)
{
    if (!cue) return false;
    memset(cue,0,sizeof *cue);
    FILE *f=fopen(path,"rb");
    if (!f) return false;
    char *raw=NULL,*text=NULL;
    bool ok=false;
    if (fseek(f,0,SEEK_END)) goto done;
    long len=ftell(f);
    if (len<=0 || len>256*1024 || fseek(f,0,SEEK_SET)) goto done;
    raw=malloc((size_t)len+1);
    if (!raw || fread(raw,1,(size_t)len,f)!=(size_t)len || memchr(raw,0,(size_t)len)) goto done;
    raw[len]=0;
    text=decode(raw,(size_t)len);
    if (!text) goto done;
    char *line=text;
    if (!strncmp(line,"\xef\xbb\xbf",3)) line+=3;
    char file[EPASS_CUE_NAME]="";
    epass_cue_track_t pending={0};
    bool in_track=false,indexed=false;
    char *save=NULL;
    for (char *row=strtok_r(line,"\r\n",&save); row; row=strtok_r(NULL,"\r\n",&save)) {
        while (isspace((unsigned char)*row)) ++row;
        char *arg=row;
        while (*arg && !isspace((unsigned char)*arg)) ++arg;
        if (!*arg) continue;
        *arg++=0;
        while (isspace((unsigned char)*arg)) ++arg;
        if (!strcasecmp(row,"FILE")) {
            if (in_track && !indexed) goto done;
            in_track=false;
            if (*arg!='"') {
                char *tail=arg;
                while (*tail && !isspace((unsigned char)*tail)) ++tail;
                *tail=0;
            }
            if (!value(arg,file,sizeof file) || !safe_file(file)) goto done;
        } else if (!strcasecmp(row,"TRACK")) {
            if ((in_track && !indexed) || !*file || cue->count>=EPASS_CUE_MAX) goto done;
            unsigned number; char mode[32];
            if (sscanf(arg,"%u %31s",&number,mode)!=2 || strcasecmp(mode,"AUDIO") ||
                number<1 || number>99 || (cue->count && number<=cue->tracks[cue->count-1].number)) goto done;
            memset(&pending,0,sizeof pending);
            pending.number=number;
            strcpy(pending.file,file);
            strcpy(pending.performer,cue->performer);
            in_track=true;indexed=false;
        } else if (!strcasecmp(row,"TITLE") || !strcasecmp(row,"PERFORMER")) {
            bool title=!strcasecmp(row,"TITLE");
            char *dest=in_track ? (title ? pending.title : pending.performer)
                                : (title ? cue->title : cue->performer);
            if (!value(arg,dest,EPASS_CUE_TEXT)) goto done;
            if (in_track && indexed) cue->tracks[cue->count-1]=pending;
        } else if (!strcasecmp(row,"INDEX") && in_track) {
            unsigned index,m,s,fr;
            if (sscanf(arg,"%u %u:%u:%u",&index,&m,&s,&fr)!=4 || s>=60 || fr>=75 || m>71582) goto done;
            if (index!=1) continue;
            if (indexed) goto done;
            uint64_t frame=((uint64_t)m*60+s)*75+fr;
            if (frame>UINT32_MAX*75ull/1000ull) goto done;
            pending.frame=(uint32_t)frame;
            if (cue->count && !strcmp(cue->tracks[cue->count-1].file,file) &&
                pending.frame<=cue->tracks[cue->count-1].frame) goto done;
            cue->tracks[cue->count++]=pending;
            indexed=true;
        }
    }
    ok=cue->count>0 && (!in_track || indexed);
done:
    fclose(f);free(raw);free(text);
    if (!ok) memset(cue,0,sizeof *cue);
    return ok;
}

bool epass_cue_ref_id(const char *path,char *cue,size_t cap,unsigned *number)
{
    if (!path || !cue || !cap || !number) return false;
    const char *slash=strrchr(path,'/');
    if (!slash || slash-path<4 || strncasecmp(slash-4,".cue",4) ||
        strlen(slash+1)!=2 || !isdigit((unsigned char)slash[1]) ||
        !isdigit((unsigned char)slash[2])) return false;
    unsigned n=(unsigned)((slash[1]-'0')*10+slash[2]-'0');
    size_t len=(size_t)(slash-path);
    if (!n || len>=cap) return false;
    memcpy(cue,path,len);cue[len]=0;*number=n;
    return true;
}

bool epass_cue_ref_resolve(const char *path,epass_cue_ref_t *ref)
{
    if (!ref) return false;
    memset(ref,0,sizeof *ref);
    if (!epass_cue_ref_id(path,ref->cue,sizeof ref->cue,&ref->number)) return false;
    epass_cue_t *cue=malloc(sizeof *cue);
    if (!cue) return false;
    bool ok=false;
    if (epass_cue_read(ref->cue,cue)) {
        for (size_t i=0;i<cue->count;i++) {
            const epass_cue_track_t *track=&cue->tracks[i];
            if (track->number!=ref->number) continue;
            const char *base=strrchr(ref->cue,'/');
            size_t dir=base ? (size_t)(base-ref->cue+1) : 0;
            int n=snprintf(ref->audio,sizeof ref->audio,"%.*s%s",(int)dir,ref->cue,track->file);
            if (n<0 || (size_t)n>=sizeof ref->audio) break;
#ifndef _WIN32
            struct stat st;
            if (lstat(ref->audio,&st) || !S_ISREG(st.st_mode)) break;
#endif
            ref->start_frame=track->frame;
            if (i+1<cue->count && !strcmp(track->file,cue->tracks[i+1].file))
                ref->end_frame=cue->tracks[i+1].frame;
            strcpy(ref->title,track->title);strcpy(ref->performer,track->performer);
            strcpy(ref->album,cue->title);strcpy(ref->album_artist,cue->performer);
            ok=true;
            break;
        }
    }
    free(cue);
    return ok;
}

bool epass_cue_ref_media(const char *path,char *out,size_t cap)
{
    if (!path || !out || !cap) return false;
    char cue[1024];unsigned number;
    const char *media=path;
    epass_cue_ref_t ref;
    if (epass_cue_ref_id(path,cue,sizeof cue,&number)) {
        if (!epass_cue_ref_resolve(path,&ref)) return false;
        media=ref.audio;
    }
    int n=snprintf(out,cap,"%s",media);
    return n>=0 && (size_t)n<cap;
}

bool epass_cue_find_for_audio(const char *path,char *out,size_t cap)
{
    if (!path || !out || !cap) return false;
    const char *slash=strrchr(path,'/');
    const char *base=slash ? slash+1 : path;
    size_t prefix=slash ? (size_t)(slash-path+1) : 0;
    char dir[1024],best[1024]="";
    if (prefix>=sizeof dir) return false;
    if (prefix) {memcpy(dir,path,prefix);dir[prefix]=0;}
    else strcpy(dir,".");
    DIR *d=opendir(dir);
    if (!d) return false;
    epass_cue_t *cue=malloc(sizeof *cue);
    if (!cue) {closedir(d);return false;}
    struct dirent *ent;
    while ((ent=readdir(d))) {
        const char *ext=strrchr(ent->d_name,'.');
        if (!ext || strcasecmp(ext,".cue") || ent->d_name[0]=='.') continue;
        char candidate[1024];
        int n=snprintf(candidate,sizeof candidate,"%.*s%s",(int)prefix,path,ent->d_name);
        if (n<=0 || (size_t)n>=sizeof candidate || (*best && strcmp(best,candidate)<=0)) continue;
#ifndef _WIN32
        struct stat st;
        if (lstat(candidate,&st) || !S_ISREG(st.st_mode)) continue;
#endif
        if (!epass_cue_read(candidate,cue)) continue;
        for (size_t i=0;i<cue->count;i++) {
            if (!strcmp(cue->tracks[i].file,base)) {strcpy(best,candidate);break;}
        }
    }
    closedir(d);free(cue);
    int n=snprintf(out,cap,"%s",best);
    return *best && n>0 && (size_t)n<cap;
}

static bool recording_sidecar(const char *audio,const char *extension,char *out,size_t cap)
{
    if (!audio || !extension || !out || !cap) return false;
    const char *slash=strrchr(audio,'/'),*dot=strrchr(audio,'.');
    if (!dot || (slash && dot<slash) || strcasecmp(dot,".wav")) return false;
    int n=snprintf(out,cap,"%.*s%s",(int)(dot-audio),audio,extension);
    return n>0 && (size_t)n<cap;
}

unsigned epass_cue_recording_load(const char *audio,uint32_t duration_ms,unsigned *out,unsigned cap)
{
    char path[1024];
    if (!out || !cap || !recording_sidecar(audio,".cue",path,sizeof path)) return 0;
    const char *name=strrchr(audio,'/');
    name=name ? name+1 : audio;
    epass_cue_t *cue=malloc(sizeof *cue);
    unsigned count=0;
    if (cue) {
        bool valid=epass_cue_read(path,cue);
        for (size_t i=0;valid && i<cue->count;i++) if (strcmp(cue->tracks[i].file,name)) valid=false;
        if (valid) {
            for (size_t i=0;i<cue->count && count<cap;i++) {
                unsigned ms=epass_cue_ms(cue->tracks[i].frame);
                if (ms && (!duration_ms || ms<duration_ms)) out[count++]=ms;
            }
            free(cue);return count;
        }
        free(cue);
    }
    if (!recording_sidecar(audio,".marks",path,sizeof path)) return 0;
    FILE *f=fopen(path,"r");
    if (!f) return 0;
    unsigned ms;
    while (count<cap && fscanf(f,"%u",&ms)==1)
        if (ms && (!duration_ms || ms<duration_ms) && (!count || ms>out[count-1]))
            out[count++]=ms;
    fclose(f);
    return count;
}

bool epass_cue_recording_save(const char *audio,const unsigned *ms,unsigned count)
{
    char path[1024];
    if (!recording_sidecar(audio,".cue",path,sizeof path) || count>98 || (count && !ms)) return false;
    const char *name=strrchr(audio,'/');name=name ? name+1 : audio;
    if (strpbrk(name,"\r\n\"")) return false;
    char *text=malloc(8192);
    if (!text) return false;
    int used=snprintf(text,8192,"FILE \"%s\" WAVE\n  TRACK 01 AUDIO\n    TITLE \"Start\"\n    INDEX 01 00:00:00\n",name);
    bool ok=used>0 && used<8192;
    unsigned track=2,last=0;
    for (unsigned i=0;ok && i<count;i++) {
        unsigned frame=(unsigned)(((uint64_t)ms[i]*75+500)/1000);
        if (frame<=last) continue;
        int n=snprintf(text+used,8192-(size_t)used,
                       "  TRACK %02u AUDIO\n    TITLE \"Mark %u\"\n    INDEX 01 %02u:%02u:%02u\n",
                       track,track-1,frame/4500,frame/75%60,frame%75);
        if (n<0 || (size_t)n>=8192-(size_t)used) {ok=false;break;}
        used+=n;last=frame;++track;
    }
    if (ok) ok=epass_replace_file(path,text,(size_t)used);
    free(text);return ok;
}

void epass_cue_recording_discard(const char *audio)
{
    char path[1024];
    if (recording_sidecar(audio,".cue",path,sizeof path)) remove(path);
}
