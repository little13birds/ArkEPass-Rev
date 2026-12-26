# 通行证扩展板

改版作者 littlebird · [ArkEPass-Rev Fork](https://github.com/little13birds/ArkEPass-Rev) · Original [Rhodes E-Pass](https://github.com/rhodesepass)。

基于 [Rhodes E-Pass v0.6 0603](https://github.com/rhodesepass/hardware/tree/jlc0.6) 修改。硬件沿用 [CERN-OHL-P-2.0](LICENSE)。改动包括 TAC5242 耳机与麦克风、LSM6DS3TR-C 姿态传感器、调试接口和电池采样。用嘉立创 EDA 专业版打开对应目录的 epro2，选择含有 `_v0.6_0603_imu_codec` 的设计及对应 PCB。新制板优先选择 **rev2**。

| 版本 | 设计资料 | LRCLK | 电池采样 |
|---|---|---|---|
| rev1 首板 | [11 月 30 日工程](rev1/ProPrj_passport_prj_remake_2026-11-30.epro2) · [设计 BOM](rev1/BOM.csv) · [实购交互 BOM](rev1/InteractiveBOM_rev1_purchased_2026-12-03.html) | 原图误接 PA0，需要返修 | 返修后 PA2 / ADC2 |
| rev2 修正版 | [12 月 10 日工程](rev2/ProPrj_passport_prj_remake_2026-12-10.epro2) · [设计 BOM](rev2/BOM.csv) | PA1 直连 | 保留 R1，PA0 / ADC0 |

两版使用 [同一份板型配置](board-revisions.json)。PE3 是 BCLK，PE6 到 Codec DIN，PE5 接 Codec DOUT。耳机套筒 AUDIO_SLEEVE 为共模输出和感测节点，勿接系统 GND。IMU 走 SPI1，PE7 至 PE10 依次为 CS、MOSI、SCK、MISO，采用轮询。

## rev1 返修

仅适用于原版首板。断电拆除 0 Ω 的 R1，把 R1.2 接至 U8.3 FSYNC 所在网络。这样 U4.65 和 U4.66 连通，固件用 PA1 输出时钟，保持 PA0 高阻。将 R1.1 电池分压节点飞至 J2.7 / GPADC_3 / U4.64。保留分压滤波，切勿把电池正极直接接到 ADC。上电前检查 R1 两端已隔离、时钟与相邻供电引脚无短路。rev2 跳过以上步骤。

## 怎样看 BOM

CSV 来自工程器件库属性，按料号、封装与规格归组，包含测试点、定位点和机械件。空字段表示工程没有提供该属性。采购前按位号核对电气参数、实际封装与是否装配。U1 的库名为 GEK100xx，首板备料为 10013，U7 为 PW1515。屏幕、排线、电池和外壳需单独核对。

首板交互 BOM 请下载到本地用浏览器打开，可按位号定位实购替代料。它仅对应 rev1。rev2 提供工程设计值，未单独核验实购物料。


### 同容量电容核对

| 位号 | 工程规格 | 立创编号 |
|---|---|---|
| C51、C53、C55 | 10 µF 16 V | C7472959 |
| 其余 10 µF | 10 V | C6119842 |
| C52、C57～C61 | 1 µF 25 V | C29936 |
| C40 | 1 µF 50 V，原料曾停售，采购时核对替代型号 | C6119852 |
| 其余 1 µF | 50 V | C20070310 |
| C3、C9、C11 | 220 pF，0402 | C301934 |
| C27、C28 | 22 pF，0603 | C1653 |

两版工程的电容分组相同。实装替代请另查首板交互 BOM，勿将 22 pF 和 220 pF 混用。
