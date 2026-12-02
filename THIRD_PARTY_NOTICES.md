# 第三方软件与素材声明

ok-ap-lite 的项目许可为 GNU Affero General Public License v3。GitHub Release 附件 `THIRD_PARTY_NOTICES.zip` 汇集了各组件的发布声明、许可原文和来源清单。压缩包里的 `SOURCES.json` 记录版本、下载地址和内容校验值。对应的程序源码、构建脚本和资源生成方式随同一 Git 标签提供。[项目许可](LICENSE) · [源码与发行版](https://github.com/AliceJump/ok-ap-lite/releases)

## 上游项目和素材

本项目从 `longer-sausage/ok-ap` 的固定提交 `10da24a4fef70eb3fb0861b6f414064fdec557db` 移植游戏任务、识别方法和配置。模板、回归画面和游戏标识中涉及的游戏作品，其权利归对应权利人所有。[上游源码与贡献者](https://github.com/longer-sausage/ok-ap/tree/10da24a4fef70eb3fb0861b6f414064fdec557db) · [上游许可](https://github.com/longer-sausage/ok-ap/blob/10da24a4fef70eb3fb0861b6f414064fdec557db/LICENSE)

上游的自动化框架是 ok-script。原生移植参考了它的任务接口、截图与配置约定。感谢 ok-oldking 及贡献者。`ok-script 3.0.14` 的发布方文本为 Apache License 2.0 加 Commons Clause v1.0 和附加条款。托盘菜单的操作和动效参考了 AliceJump 的 codex-muti。[ok-script 项目](https://github.com/ok-oldking/ok-script) · [该版本框架声明](third_party/notices/ok-script-3.0.14.txt) · [codex-muti](https://github.com/AliceJump/codex-muti)

## 原生视觉组件

- **OpenCV 4.12.0**。程序以按需加载的原生模块提供 `core`、`imgproc` 和 `photo` 功能，源代码固定到 `49486f61fb25722cbcf586b7f4320921d46fb38e`。OpenCV 项目使用 Apache License 2.0。随附旧 BSD 声明和各模块源文件中的许可证及署名，含图像处理实现的独立版权声明。[固定源码](https://github.com/opencv/opencv/tree/49486f61fb25722cbcf586b7f4320921d46fb38e) · [Apache 许可](src/jenga/vision/licenses/OpenCV.txt) · [许可变更说明](third_party/notices/OpenCV-license-change.txt) · [模块内声明](third_party/notices/OpenCV-module-source-notices.txt)
- **Berkeley SoftFloat Release 3c**。OpenCV 核心模块的浮点实现包含 John R. Hauser 和加州大学董事会的 BSD 条款。[原始声明](https://github.com/opencv/opencv/blob/49486f61fb25722cbcf586b7f4320921d46fb38e/modules/core/3rdparty/SoftFloat/COPYING.txt) · [随附原文](src/jenga/vision/licenses/SoftFloat.txt)
- **zlib 1.3.1**。视觉模块静态链接 OpenCV 快照内的 zlib。版权所有者为 Jean-loup Gailly 和 Mark Adler。[上游源码](https://github.com/opencv/opencv/tree/49486f61fb25722cbcf586b7f4320921d46fb38e/3rdparty/zlib) · [随附原文](src/jenga/vision/licenses/zlib.txt)

## 文字识别与正则组件

文字功能通过组件管理器显式安装，也支持导入同版发行的本地 `.okpkg` 文件。`ocr-core` 提供检测模型和 CPU 运行库，`ocr-main` 提供基础识别头和字典，`ocr-ko` 提供韩语识别头和字典，`ocr-regex` 提供正则匹配。每包都保留相应的许可原文。校验后的文件位于 `%LOCALAPPDATA%\ok-ap-lite\components\<组件ID>\<包校验值>\`，程序只在使用相应功能时加载。 [固定来源与校验规则](scripts/prepare_ocr.py) · [组件文件清单](scripts/export_ocr_components.py)

| 组件 | 发行中使用的内容与条款 |
| --- | --- |
| Microsoft ONNX Runtime 1.20.1 | NuGet 包 `Microsoft.ML.OnnxRuntime` 中的 Windows x64 CPU 运行库及共享 provider DLL，使用 MIT 许可，并随附完整 ThirdPartyNotices。[官方包](https://www.nuget.org/packages/Microsoft.ML.OnnxRuntime/1.20.1) · [MIT 原文](src/collection/vendor/onnxruntime-LICENSE.txt) · [上游第三方声明](third_party/notices/onnxruntime-ThirdPartyNotices.txt) |
| PaddleOCR PP-OCRv6 small | 从上游锁定的 `onnxocr-ppocrv6 0.0.1` wheel 取出检测模型、识别模型和 18,708 项字符表。模型清单声明 Apache-2.0，并记录 PaddlePaddle 原始模型的提交与 SHA-256。[模型包](https://pypi.org/project/onnxocr-ppocrv6/0.0.1/) · [检测模型](https://huggingface.co/PaddlePaddle/PP-OCRv6_small_det_onnx/tree/28fe5895c24fd108c19eb3e8479f4ab385fbfc62) · [识别模型](https://huggingface.co/PaddlePaddle/PP-OCRv6_small_rec_onnx/tree/b8f84f0b80c529de40b4fbb3544b84fa7233a513) · [许可原文](third_party/notices/PaddleOCR-Apache-2.0.txt) |
| PaddleOCR Korean PP-OCRv5 mobile | 选择韩语时使用 PaddlePaddle 官方韩语 ONNX 识别模型，固定提交 `5c6f574b8e2230adf4287b33e736d71b9fabd28e`。随附字典按发布方 `inference.yml` 中 `PostProcess.character_dict` 的原始顺序导出。该模型声明 Apache-2.0。[官方模型与配置](https://huggingface.co/PaddlePaddle/korean_PP-OCRv5_mobile_rec_onnx/tree/5c6f574b8e2230adf4287b33e736d71b9fabd28e) · [字典](src/collection/vendor/ppocrv5-korean-dict.txt) · [许可原文](third_party/notices/PaddleOCR-Apache-2.0.txt) |
| PCRE2 10.49 | 正则匹配使用 MSYS2 UCRT64 包 `mingw-w64-ucrt-x86_64-pcre2 10.49-2` 的 `libpcre2-16-0.dll`。发布源码标注 `BSD-3-Clause WITH PCRE2-exception`，其他适用署名见同一许可原文。[PCRE2 发布](https://github.com/PCRE2Project/pcre2/releases/tag/pcre2-10.49) · [MSYS2 包](https://packages.msys2.org/packages/mingw-w64-ucrt-x86_64-pcre2) · [许可全文](src/collection/vendor/pcre2-LICENCE.md) · [COPYING](third_party/notices/pcre2-COPYING.txt) |
| Microsoft Visual C++ Runtime | ONNX 原生运行库使用 Microsoft 官方 VS 2022 x64 CRT Redist `14.44.35211` 中四个 app-local DLL，分别是 `msvcp140.dll`、`msvcp140_1.dll`、`vcruntime140.dll` 和 `vcruntime140_1.dll`。发行者的再分发权取决于其 Visual Studio 许可及微软可再分发文件清单。许可证原件随包保留。[微软许可页](https://visualstudio.microsoft.com/license-terms/vs2022-cruntime/) · [可再分发代码清单](https://learn.microsoft.com/en-us/visualstudio/releases/2022/redistribution) · [原始许可文件](src/collection/vendor/Microsoft-VC-runtime-license.docx) |

## 构建运行库

Windows 发布流程使用 MSVC。使用仓库支持的 Zig 0.14.1 自行构建时，对应的 LLVM libc++、libc++abi、libunwind、MinGW-w64 和 Zig 运行时代码保留其原有条款。LLVM 文件包含 LLVM exception 和相应旧许可，MinGW-w64 的例外和不同组成部分见其 COPYING。[Zig 固定源码](https://github.com/ziglang/zig/tree/0.14.1) · [各工具链随附声明](third_party/notices/toolchains)

在已准备好依赖的 Windows 构建目录，可单独运行 `python scripts/collect_notices.py --ocr-dir build/ocr --output build/THIRD_PARTY_NOTICES.zip` 重新生成同一套许可附件。

## 家园订单与地图组件

订单名称转换使用 OpenCC 1.2.0 的简繁词条。地图组件使用上游公开的底图、投影和点位，构建时生成参考特征。定位 DLL 使用 OpenCV 的 features2d、FLANN 和 calib3d。[OpenCC 许可](third_party/notices/OpenCC.txt) · [地图视觉模块声明](src/map/vision/licenses/OpenCV-map-module-notices.txt)
