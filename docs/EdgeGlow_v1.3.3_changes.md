# EdgeGlow 1.3.3：修复弹窗版本描述乱码

## 问题与根因

- Windows 托盘气泡的标题栏显示的是 exe 版本资源中的 `FileDescription`。
- `src/resource.rc` 通过 `version.h` 引用了 `L"EdgeGlow 坐姿疲劳提醒"` 宽字符串；MinGW `windres` 处理 `L"..."` 时把 UTF-8 字节按有符号单字节扩展为 `U+FFxx`，导致资源中保存了乱码（正文运行时字符串正常，仅标题栏乱码）。
- 安装器 `installer/setup.rc` 的中文 `FileDescription` 同样受 windres 代码页影响。

## 实现

- `src/version.h`：`EDGEGLOW_FILE_DESC` 改为非 `L` 前缀的 UTF-8 字符串（仅供 RC 使用）。
- `src/resource.rc`：顶部声明 `#pragma code_page(65001)`。
- `CMakeLists.txt`：MinGW 下为 `src/resource.rc` 添加 `--codepage=65001`。
- `installer/setup.rc`：顶部声明 `#pragma code_page(65001)`。
- `tools/package.py`：`windres` 编译 `setup.rc` 时添加 `--codepage=65001`。

## 验证

- 重新编译后 `build-real/bin/EdgeGlow.exe` 的 `FileDescription` 码点为 `0045 0064 0067 0065 0047 006C 006F 0077 0020 5750 59FF 75B2 52B3 63D0 9192`，即正确的 `EdgeGlow 坐姿疲劳提醒`。
- `installer/setup.rc` 使用新参数可正常编译；90/90 单元测试通过。
