# 自动收集与 OCR 回归样本

矿石与树木图片来自上游的采集录像回归集。普通拾取图片裁自同一提交的 `ok_templates/screenshot_20261127_005435.png`，保留选中键、图标和名称所在区域。[上游采集样本](https://github.com/longer-sausage/ok-ap/tree/be97f3f2f7f6dba55f2ac1d3f07091fa7f04f3ca/tests/fixtures/gathering)

`label-*.png` 是按游戏名称行尺寸生成的离线文字测试图，用于验证繁体中文、英语、日语、韩语和西班牙语的完整模型推理。简体中文的置信度和文本框直接从录像样本验证。
