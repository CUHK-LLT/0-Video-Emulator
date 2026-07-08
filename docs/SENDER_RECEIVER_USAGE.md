# Sender / Receiver 中文使用说明

本文档说明当前工程中 `bin/sender` 和 `bin/receiver` 的功能、主要选项、运行方式和输出文件。

当前工程用于研究低时延 AV1 分层视频传输。发送端可以从固定视频源读取真实视频并编码为 AV1，也可以发送填充负载做协议实验；接收端可以解析 RTP-like/AV1 DD/custom header，重组 AV1 分片，按 deadline 选择最高可解码层，并输出接收、播放、解码和质量评估所需日志。

## 1. 构建

在仓库根目录运行：

```bash
make
```

生成：

```text
bin/sender
bin/receiver
bin/relay
```

源码目录：

```text
AV1_SENDER/    sender、AV1 encoder、video source、rate estimator
AV1_RECEIVER/  receiver、AV1 decoder、frame reassembly
AV1_RELAY/     relay 中间节点
Util/          公共协议头
scripts/       离线分析和质量评估脚本
test_inputs/   固定输入视频，例如 test_inputs/video.mp4
testlogs/      实验输出日志，默认可清理
```

## 2. Sender 功能

`bin/sender` 负责：

- 读取固定视频源，并通过 FFmpeg 解码/缩放为 I420。
- 调用 libaom AV1 encoder，支持单层真实编码和 L2T1 空间分层编码。
- 将 encoded frame 按 MTU 分片。
- 给每个 packet 写入 RTP fixed header、RTP extension、AV1 Dependency Descriptor 和 `stream_payload_header`。
- 在 header 中标注 `frame_id`、`packet_id`、`frame_packet_count`、`spatial_id`、`temporal_id`、deadline、priority、依赖标记等信息。
- 接收 receiver 返回的 RTCP-like feedback。
- 可按 receiver 返回的 loss report 重传缓存中的原始 packet。
- 调用码率估计器输出 `target_bitrate_bps`。
- 可选择让 AV1 encoder 跟随码率估计器变化。
- 输出 sender CSV 日志。

## 3. Sender 主要选项

### 网络与发送节奏

```text
--dst-ip IP
```

接收端或 relay 的目标 IP。默认由代码中的 `DEFAULT_DST_IP` 决定。

```text
--dst-port PORT
```

目标 UDP 端口，默认 `5201`。

```text
--bitrate RATE
```

发送侧目标码率，默认 `10M`，范围 `[250k, 100M]`。支持 `300k`、`1M`、`5Mbps` 等写法。

```text
--fps FPS
```

发送帧率，默认 `60`。

```text
--pkt-size SIZE
```

UDP payload 最大大小，默认 `1400`。真实视频分片会扣除 RTP/DD/custom header 后使用剩余空间承载 AV1 payload。

```text
--batch N
```

`sendmmsg` 批量发送数量，默认 `64`。

```text
--pacer on|off
```

是否启用全局 pacer，默认 `off`。注意：当前真实视频 `--input` 模式要求 `--pacer off`。

```text
--pacer-window-ms N
```

pacer tick 窗口，默认 `5` ms。

```text
--retransmit on|off
```

收到 receiver 的 RTCP-like loss report 后，是否从发送端缓存中按原始 `send_seq` 重传缺失 packet。默认 `off`。开启后重传包保持原始 RTP header、`send_seq` 和 payload；当前重传直接走 `send()`，不经过 pacer。

### Payload / AV1 层级

```text
--fill zero|random
```

不启用 `--input` 时，使用填充 payload 做协议实验。默认 `zero`。

```text
--av1-scalability off|s1t3|l2t1
```

AV1 层级语义模式：

- `off`：单层。
- `s1t3`：单空间层三时间层，用于时间层协议实验。
- `l2t1`：两空间层单时间层。S0 为基础层，S1 为增强层。

```text
--temporal-layer-ratios R0,R1,R2
```

`s1t3` 模式下各时间层发送比例，默认 `60,20,20`。

```text
--spatial-layer-ratios R0,R1
```

`l2t1` 模式下 S0/S1 发送预算比例，默认 `50,50`。真实 AV1 编码时，实际 encoded bytes 由编码器输出决定；该参数主要用于填充负载路径。

### 真实视频输入与 AV1 编码

```text
--input PATH
```

启用真实视频闭环。推荐固定输入路径：

```text
test_inputs/video.mp4
```

```text
--width W
--height H
```

编码输出分辨率，默认 `1920x1080`。必须为偶数，因为内部使用 I420。

```text
--enc-fps FPS
```

编码/采样帧率。默认等于 `--fps`。如果显式设置，会同步覆盖 sender 的 `fps`。

```text
--enc-bitrate RATE
```

AV1 encoder 目标码率，默认等于 `--bitrate`。

```text
--enc-cq Q
```

libaom constant quality 量化参数，范围 `0..63`。设置后会使用固定质量模式，而不是 CBR。

```text
--enc-cpu-used N
```

libaom realtime speed，范围 `0..10`，默认 `8`。

```text
--enc-kf N
```

最大 keyframe 间隔，默认等于编码帧率。

```text
--enc-rc fixed|estimator
```

AV1 encoder 码率控制来源：

- `fixed`：encoder 使用 `--enc-bitrate`。
- `estimator`：encoder 目标码率跟随 rate estimator 输出。

```text
--input-loop on|off
```

视频源读到 EOF 后是否循环，默认 `off`。

```text
--frame-deadline-ms MS
```

写入 packet header 的 frame deadline 元数据，默认 `100` ms。

### 码率估计器

```text
--estimator fix|naive-ewma|camel|gcc-remb
```

发送端码率估计器，默认 `naive-ewma`。

```text
--debug-estimator
```

打印估计器调试日志。

```text
--debug-naive-ewma-monitor
```

输出 naive-ewma 内部监控日志。

### 日志

```text
--log-dir PATH
```

自动生成 sender 日志的目录，默认当前目录。

```text
--log-file PATH
```

固定 sender 日志路径。设置为 `-` 时输出到 stdout。

sender CSV 列：

```text
timestamp_us
frame_id
target_bitrate_bps
send_this_frame
planned_frame_packets
sent_frame_packets
encoded_frame_bytes
encoder_target_bps_applied
encoded_s0_bytes
encoded_s1_bytes
```

## 4. Receiver 功能

`bin/receiver` 负责：

- 监听 UDP packet。
- 解析 RTP fixed header、RTP extension 和 AV1 Dependency Descriptor。
- 读取自定义 `stream_payload_header`。
- 按 `send_seq` 检测丢包。
- 返回 RTCP-like feedback / loss report。
- 按 `frame_id` 和 `packet_id` 重组 AV1 frame。
- 在 L2T1 模式下按 `temporal_unit_id` 收集 S0/S1。
- S1 完整时选择 S1；S1 缺失但 S0 完整时按 deadline/enhancement wait 回落到 S0。
- 调用 libaom decoder 更新最新 decoded YUV 帧缓存。
- 按 `--playout-fps` 的播放时钟定时输出最新帧到按层 YUV 文件。
- 可选通过 SDL2 窗口直接显示解码画面（`--display on`）。
- 输出接收日志、播放日志、解码日志、实时 YUV 写入日志和按层 YUV 文件。

## 5. Receiver 主要选项

### 网络

```text
--bind-ip IP
```

监听 IP，默认 `0.0.0.0`。

```text
--bind-port PORT
```

监听 UDP 端口，默认 `5201`。

```text
--rcvbuf BYTES
```

socket receive buffer，默认 `8388608`。

```text
--idle-timeout MS
```

超过该时间未收到 packet 时结束当前 session 并刷新日志，默认 `2000` ms。

### 播放与 deadline

```text
--deadline-ms MS
```

每个 temporal unit 的播放 deadline，默认 `100` ms。

```text
--playout-fps FPS
```

stall 统计使用的播放帧率，默认 `60`。

```text
--enh-wait-ms MS
```

等待增强层 S1 的时间预算。默认等于 `--deadline-ms`。如果超时后 S1 仍未完整，但 S0 完整，则 receiver 会回落解码 S0。

### AV1 解码

```text
--decode-av1 on|off
```

是否对完整 AV1 frame 做真实解码，默认 `on`。

```text
--operating-point N
```

AV1 decoder operating point，默认 `-1`，表示全部。

```text
--max-frame-bytes N
```

单个重组 frame 的最大 buffer，默认 `4194304`。如果高码率/大分辨率导致 frame 较大，需要调高，例如 `8388608`。

### 屏幕显示

```text
--display on|off
```

是否在 SDL2 窗口中显示解码画面，默认 `off`。需要图形环境（X11/Wayland）。编译 receiver 需要安装 `libsdl2-dev`。

```text
--display-layer N
```

显示的 spatial layer，默认 `0`（S0）。L2T1 模式下可设为 `1` 显示 S1。

显示时机与 YUV 写盘相同，均按 `--playout-fps` 播放时钟驱动：有新帧显示新帧，无新帧时重复上一帧（画面冻结）。

### 日志

```text
--log-dir PATH
```

自动生成日志的目录，默认当前目录。

```text
--log-file PATH
```

固定 receiver 接收日志路径。设置为 `-` 时输出到 stdout。

receiver 会输出四类 CSV 和按层 YUV：

```text
recv_*.csv 或 <log-file>
playback_*.csv 或 <log-file>.playback.csv
decode_*.csv 或 <log-file>.decode.csv
realtime_yuv_*.csv 或 <log-file>.realtime_yuv.csv
dec_s0_*.yuv / dec_s1_*.yuv 或 <log-file>.dec_s0.yuv / <log-file>.dec_s1.yuv
```

decoded YUV 现在不是“解码成功立即追加写入”。receiver 解码成功后只更新内存中的最新帧缓存，`.yuv` 文件由主循环按 `--playout-fps` 定时写入：

- tick 时有新解码帧：写最新帧。
- tick 时没有新解码帧但已有上一帧：重复上一帧，表现为画面冻结。
- 短时间内解码出多帧：只保留最新帧，旧帧不会逐帧补写。
- 首帧解码前由于还不知道 raw YUV 分辨率，不写黑帧，输出从第一帧可写时开始。

`playback` CSV 列：

```text
deadline_us
temporal_unit_id
chosen_sid
stall_us
decodable_bytes
total_bytes
quality
```

`decode` CSV 列：

```text
timestamp_us
temporal_unit_id
chosen_sid
assembled_layers
assembled_bytes
decoded
decoded_layer_count
s0_decoded
s0_width
s0_height
s1_decoded
s1_width
s1_height
decode_status
```

`realtime_yuv` CSV 列：

```text
tick_us
layer
width
height
repeated
black
source_temporal_unit_id
source_frame_index
```

`black` 当前固定为 `0`。首帧前不写 black frame，避免 raw YUV 文件在分辨率未知时生成不可播放帧。

播放 raw YUV 时需要手动指定像素格式、分辨率和帧率。例如单层 1920x1080@60：

```bash
ffplay -f rawvideo -pixel_format yuv420p -video_size 1920x1080 -framerate 60 testlogs/single/recv.csv.dec_s0.yuv
```

L2T1 示例中 S0 通常是 960x540，S1 是 1920x1080：

```bash
ffplay -f rawvideo -pixel_format yuv420p -video_size 960x540 -framerate 60 testlogs/l2t1_full/recv.csv.dec_s0.yuv
ffplay -f rawvideo -pixel_format yuv420p -video_size 1920x1080 -framerate 60 testlogs/l2t1_full/recv.csv.dec_s1.yuv
```

## 6. 常见运行方式

### 6.1 单层真实 AV1 编解码闭环

终端 1：

```bash
mkdir -p testlogs/single

./bin/receiver \
  --bind-ip 127.0.0.1 --bind-port 5201 \
  --log-file testlogs/single/recv.csv \
  --deadline-ms 120 \
  --playout-fps 60 \
  --decode-av1 on \
  --max-frame-bytes 8388608 \
  --display on
```

终端 2：

```bash
./bin/sender \
  --dst-ip 127.0.0.1 --dst-port 5201 \
  --bitrate 1000k --fps 60 --pkt-size 1200 \
  --estimator fix \
  --av1-scalability off \
  --input test_inputs/video.mp4 \
  --width 1920 --height 1080 --enc-fps 60 \
  --enc-bitrate 1000k --enc-cpu-used 8 \
  --frame-deadline-ms 120 \
  --log-file testlogs/single/send.csv
```

### 6.2 L2T1 真实 AV1 分层闭环

终端 1：

```bash
mkdir -p testlogs/l2t1_full

./bin/receiver \
  --bind-ip 127.0.0.1 --bind-port 5201 \
  --log-file testlogs/l2t1_full/recv.csv \
  --deadline-ms 120 \
  --playout-fps 60 \
  --decode-av1 on \
  --max-frame-bytes 8388608 \
  --enh-wait-ms 80
```

终端 2：

```bash
./bin/sender \
  --dst-ip 127.0.0.1 --dst-port 5201 \
  --bitrate 1000k --fps 60 --pkt-size 1200 \
  --estimator fix \
  --av1-scalability l2t1 \
  --input test_inputs/video.mp4 \
  --width 1920 --height 1080 --enc-fps 60 \
  --enc-bitrate 1000k --enc-cpu-used 8 \
  --enc-kf 60 \
  --frame-deadline-ms 120 \
  --log-file testlogs/l2t1_full/send.csv
```

预期：

- `decode.csv` 中 `chosen_sid=1`。
- `decoded_layer_count=2`。
- `s0_width=960`、`s0_height=540`。
- `s1_width=1920`、`s1_height=1080`。
- `playback.csv` 中 `stall_us=0`。

### 6.3 丢弃增强层，验证 receiver 回落到 S0

终端 1：

```bash
mkdir -p testlogs/l2t1_drop_s1

./bin/receiver \
  --bind-ip 127.0.0.1 --bind-port 5202 \
  --log-file testlogs/l2t1_drop_s1/recv.csv \
  --deadline-ms 120 \
  --playout-fps 60 \
  --decode-av1 on \
  --max-frame-bytes 8388608 \
  --enh-wait-ms 40
```

终端 2：

```bash
./bin/relay \
  --bind-ip 127.0.0.1 --bind-port 5201 \
  --dst-ip 127.0.0.1 --dst-port 5202 \
  --drop-spatial-above 0
```

终端 3：

```bash
./bin/sender \
  --dst-ip 127.0.0.1 --dst-port 5201 \
  --bitrate 1000k --fps 60 --pkt-size 1200 \
  --estimator fix \
  --av1-scalability l2t1 \
  --input test_inputs/video.mp4 \
  --width 1920 --height 1080 --enc-fps 60 \
  --enc-bitrate 1000k --enc-cpu-used 8 \
  --frame-deadline-ms 120 \
  --log-file testlogs/l2t1_drop_s1/send.csv
```

预期：

- relay 丢弃 `spatial_id > 0`，即丢弃 S1。
- `decode.csv` 中 `chosen_sid=0`。
- `decoded_layer_count=1`。
- `s0_decoded=1`，`s1_decoded=0`。
- base layer 完整时 `stall_us=0`。

### 6.4 时间窗内丢弃增强层

```bash
./bin/relay \
  --bind-ip 127.0.0.1 --bind-port 5201 \
  --dst-ip 127.0.0.1 --dst-port 5202 \
  --drop-spatial-above 0 \
  --drop-spatial-start-ms 1000 \
  --drop-spatial-end-ms 2500
```

预期：

- 时间窗外：receiver 选择 `chosen_sid=1`。
- 时间窗内：receiver 回落到 `chosen_sid=0`。
- 如果 S0 完整，`decoded=1` 且不应 stall。

## 7. 质量评估

对 L2T1 输出做按层 PSNR/SSIM：

```bash
python3 scripts/eval_quality.py \
  --source test_inputs/video.mp4 \
  --fps 60 \
  --decode-csv testlogs/l2t1_full/recv.csv.decode.csv \
  --layer-yuv 0:testlogs/l2t1_full/recv.csv.dec_s0.yuv:960x540 \
  --layer-yuv 1:testlogs/l2t1_full/recv.csv.dec_s1.yuv:1920x1080 \
  --csv-out testlogs/l2t1_full/quality.csv
```

如果是 `--log-dir` 自动命名模式，文件名通常类似：

```text
decode_<sec>.csv
dec_s0_<sec>.yuv
dec_s1_<sec>.yuv
```

需要按实际生成文件名替换命令。

## 8. 常见注意事项

- 真实视频模式必须提供 `--input`，推荐放在 `test_inputs/video.mp4`。
- 真实视频模式当前要求 `--pacer off`。
- `--width` 和 `--height` 必须是偶数。
- 如果 encoded frame 较大，receiver 需要调高 `--max-frame-bytes`。
- L2T1 当前研究原型让 S0 每帧作为可恢复点，保证 S1 被丢弃时 S0 可连续解码；这有利于研究 deadline-aware 分层转发，但不是最高压缩效率配置。
- `testlogs/` 是实验输出目录，可以清理；`test_inputs/` 是输入资产目录，不应当作为日志一起删除。
