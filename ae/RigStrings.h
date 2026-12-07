#pragma once

// 效果在 AE 界面上显示的文字（名称、描述、按钮名等）。
// 官方模板的做法：字符串表 + GetStringPtr()，PiPL 里的名字在 RigPiPL.r 中单独写。
//
// 注意：
//   - StrIDType 的枚举顺序必须和 RigStrings.cpp 里的字符串表一一对应；
//   - 字符串是 UTF-8 编码（GlobalSetup 里设置了 PF_OutFlag2_STRINGS_ARE_UTF8），
//     所以可以直接写中文。

#ifndef RIG_STRINGS_H
#define RIG_STRINGS_H

typedef enum
{
    StrID_NONE = 0,
    StrID_Name,
    StrID_Description,
    StrID_OpenEditor_Name,
    StrID_OpenEditor_Label,
    StrID_Version_Name,
    StrID_NUMTYPES
} StrIDType;

#endif // RIG_STRINGS_H
