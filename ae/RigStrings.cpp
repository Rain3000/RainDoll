// 效果在 AE 界面上显示的文字表。
//
// 官方 SDK 的 String_Utils.h 通过 GetStringPtr(int) 取字符串；
// 字符串表按 { 字符串编号, 字符串内容 } 交替排列。
//
// 编码：UTF-8（GlobalSetup 里设置了 PF_OutFlag2_STRINGS_ARE_UTF8）。

#include "RigPlugin.h"

typedef struct
{
    A_u_long index;
    A_char str[256];
} TableString;

TableString g_strs[StrID_NUMTYPES] = {
    StrID_NONE,
    "",
    StrID_Name,
    "RainDoll",
    StrID_Description,
    "RainDoll - 2D Bone & Pin Animation Plugin for After Effects",
    StrID_OpenEditor_Name,
    "Open Editor",
    StrID_OpenEditor_Label,
    "Open Editor",
    StrID_Version_Name,
    "Version (Internal)",
};

extern "C" char* GetStringPtr(int strNum);

char* GetStringPtr(int strNum)
{
    if (strNum < 0 || strNum >= StrID_NUMTYPES)
    {
        return g_strs[StrID_NONE].str;
    }
    return g_strs[strNum].str;
}
