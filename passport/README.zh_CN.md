<p align="right">
  <strong>简体中文</strong> · <a href="README.md">English</a>
</p>

# Living QR Passport 协议（`v0.1.0`）

本目录定义 **Living QR Experiment（养 QR 实验）** 的最小跨 Fork 状态规范、喂养脚本与 SVG 渲染器。

## 文件说明

- `passport.schema.json`：样本状态的 JSON Schema（Draft 2020-12）。
- `specimen.json`：由 GitHub Actions 或本地脚本持续更新的样本状态文件。
- `feed_qr.py`：零外部依赖的 Python 3 喂养器、LT-Code（`K=8`）喷泉码编解码器与 SVG 渲染器。
- `living-qr.svg`：渲染生成的 21×21 活体矩阵，直接嵌入分支 README 展示。

## 跨 Fork 兼容契约

所有下游 Fork 与工具必须遵守三条约定：

1. **绑定后保持 `genesisSeed` 不变**（由 Fork 仓库名哈希或硬件 MAC 生成）。
2. **完整保留 `extensions` 中的未知字段**：每次读写不得删除或覆写其他分支写入的扩展数据，避免形成数据孤岛。
3. **共用紧凑 LT-Code（`K=8`）帧格式**（`[mask, seq_lo, xor_payload...]`），保证 README 动态 SVG、AI Passport 实体屏与手机镜头之间可以离线光学提取。

## 本地使用

```bash
# 仅根据当前 specimen.json 重新渲染 SVG（不改变状态）
python3 passport/feed_qr.py --render-only

# 本地模拟喂养事件
python3 passport/feed_qr.py --event commit --commit-msg "tune wave rhythm"
python3 passport/feed_qr.py --event hotfix --hour-utc 2
python3 passport/feed_qr.py --event pr_merge --actor "contributor"
```
