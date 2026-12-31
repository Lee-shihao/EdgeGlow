#pragma once

#define EDGEGLOW_VERSION_MAJOR 1
#define EDGEGLOW_VERSION_MINOR 3
#define EDGEGLOW_VERSION_PATCH 3
#define EDGEGLOW_VERSION_BUILD 0

#define EDGEGLOW_VERSION_TEXT L"1.3.3"
#define EDGEGLOW_VERSION_COMMA 1,3,3,0
#define EDGEGLOW_COMPANY_NAME L"EdgeGlow"
#define EDGEGLOW_PRODUCT_NAME L"EdgeGlow"
// 版本资源专用非宽字符串：配合 resource.rc 的 code_page(65001) 与 windres --codepage=65001，
// 避免 RC 编译器把 UTF-8 中文按本地代码页解析成乱码。
#define EDGEGLOW_FILE_DESC "EdgeGlow 坐姿疲劳提醒"
