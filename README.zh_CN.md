<p align="right">
  <strong>简体中文</strong> · <a href="README.md">English</a>
</p>

# Living QR Passport（`feature/qr-pet-passport`）

![Living QR Specimen](passport/living-qr.svg)

> 一个软硬结合的开源实验：如果用日常代码提交、环境声音和 2.4 GHz 无线电密度持续“喂养”一张静止的黑白 QR 码，它能不能逐渐呼吸、变异，最终破壳成为持续流动的 2D 光学喷泉码？

## 本分支包含内容

本分支基于 ESP32-C3 AI Passport 硬件基线，将“仓库养 QR”与“掌上硬件”接入同一套最小协议：

1. **仓库端养 QR 实验（`passport/` + GitHub Actions）**
   - Fork 后首次喂养会自动根据仓库哈希绑定不可变的创世种子 `genesisSeed`（`GEN-XXXX-XXXX`），保存在 [passport/specimen.json](passport/specimen.json)。
   - 每次 Commit、CI 重构、深夜 Hotfix 或合并 PR 都会触发 [.github/workflows/living-qr-feed.yml](.github/workflows/living-qr-feed.yml)，自动推进演化并重绘 [passport/living-qr.svg](passport/living-qr.svg)。
   - 样本会依次经历 4 个阶段（`DORMANT` → `STIRRING` → `MUTATING` → `AWAKE`）：从死板黑白静码，到像素轻微呼吸、边缘渗出酸彩与 `bi-bi...` 遥测异常，最终在破壳后切入 **8 块 LT-Code 动态喷泉码流（`K=8`）**。
   - `extensions` 内的未知字段会在每次读写时原样保留，确保不同 Fork 之间兼容互通（详见 [passport/README.zh_CN.md](passport/README.zh_CN.md)）。

2. **ESP32-C3 掌上固件（`main/`）**
   - 面向 240×320 圆角屏（`BSP_LVGL_SCREEN_RADIUS = 30`）完全重新设计的深黑实验终端界面（独立于基线硬件测试菜单）。
   - **MATRIX 主界面**：实时渲染 21×21 活体矩阵（`DORMANT` 纯黑白 → `MUTATING` 呼吸变色 → `AWAKE` 喷泉流），右上角默认显示 CW2017 实时电量（不可用时优雅隐藏）。
   - **FEED 声学喂养（ES8311 麦克风）**：以极低内存流式采样真实环境音，自动区分低频长鸣、高频碎拍与有机杂响，喂入样本并在扬声器合成无语 `bi-bi-bi` 回应。
   - **WAVE 环境波扫描（ESP32-C3 Wi-Fi STA）**：不连网、不存凭证，仅扫描周边 2.4 GHz 频段密度并转化为非力学波养分，展示三轴波质与有机↔秩序偏移。
   - **FOUNTAIN 光学传灵模式**：将当前样本 DNA 折叠为实时 21×21 LT-Code（`K=8`）喷泉码帧流，支持酸性彩码 / 高对比黑白码切换与帧率调节，供手机断网光学提取。
   - **NVS 持久化**：样本创世编码、演化阶段、三轴波质与修订号自动存入 NVS，断电重启不丢失。

## 三键交互说明（ESP32-C3）

| 按键 | 短按 | 长按 |
| --- | --- | --- |
| `UP` | 切换到上一视图（`MATRIX` / `FEED` / `WAVE` / `FOUNTAIN`） | — |
| `DOWN` | 切换到下一视图（`MATRIX` / `FEED` / `WAVE` / `FOUNTAIN`） | — |
| `OK` | 视图主操作：`MATRIX` 触发 `bi-bi-bi` 脉动、`FEED` 采样麦克风、`WAVE` 扫描周边 Wi-Fi、`FOUNTAIN` 切换彩码/黑白码 | `MATRIX` 快捷切换喷泉码模式；`FEED` 触发离线模拟声波喂养；`FOUNTAIN` 循环切换帧率（`4`/`6`/`8` FPS） |

## 本地验证

```bash
./tools/validate.sh --static    # 仓库规范、passport 协议测试与 C 主机单元测试
./tools/validate.sh --firmware  # ESP-IDF 5.5.3 esp32c3 固件构建与镜像校验
```

硬件资料与上游 BSP 说明请参见 [docs/README.zh_CN.md](docs/README.zh_CN.md)。
