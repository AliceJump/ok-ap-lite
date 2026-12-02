# 祖赞卡之梯回归样本

八张 960 × 540 图像来自上游的测试截图，覆盖进入、完成、日服重试界面、投放后重识别和三种落点判定。两类程序使用同一份原始参考图。运行时只将 `assets/jenga` 中的参考图打包到识别模块。这些回归画面只用于测试。[上游截图和轨迹](https://github.com/longer-sausage/ok-ap/tree/be97f3f2f7f6dba55f2ac1d3f07091fa7f04f3ca/tests/fixtures/jenga)

`motion.json.gz` 包含上游 14 个 JSON 文件中的 17 条记录，以及一条成功按键、收到判定、重新观测的轨迹。期望结果来自上游任务实际创建的预测器，释放范围为 400 毫秒。每个样本核对是否出手、释放时间、下落时长、原生碰撞面容差和预计偏移。八字轨迹顶点的反正弦求解对浮点舍入敏感，因此生成器也在原版算法上取不超过 64 个双精度 ULP 的坐标扰动，保留原版给出的不同结果。测试要求输出与其中一份完整预测一致，并单独检查接触误差界限。[原版预测器](https://github.com/longer-sausage/ok-ap/blob/be97f3f2f7f6dba55f2ac1d3f07091fa7f04f3ca/src/tasks/trigger/auto_jenga_task.py)

日常构建通过 `python tests/jenga/test_jenga.py build/okap-vision.dll` 回放上述数据。更新所对照的上游版本时，在安装了上游开发依赖的 Python 环境中运行 `python tests/jenga/generate_cases.py <上游仓库路径>`，并检查图像与期望结果的差异。
