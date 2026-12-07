#pragma once

// 效果插件的公共头文件。
//
// 这里集中做几件事：
//   - 在包含 AE 头文件前定义 PF_DEEP_COLOR_AWARE（让 AE 以 16bpc 调用渲染）；
//   - 引入官方模板需要的 AE SDK 头文件；
//   - 声明插件版本号、参数编号和入口函数。

#ifndef RIG_PLUGIN_H
#define RIG_PLUGIN_H

// 必须在 AE_Effect.h 之前定义，AE 才会以深色（16bpc）数据调用插件。
#ifndef PF_DEEP_COLOR_AWARE
#define PF_DEEP_COLOR_AWARE 1
#endif

#include "AEConfig.h"

// 官方模板（Skeleton.h）定义的老式类型和查表常量。
// AEFX_ChannelDepthTpl.h 等 SDK 工具头文件需要它们；Windows 的
// WIN32_LEAN_AND_MEAN 会去掉 winsock 里的同名 typedef，所以这里显式补齐。
typedef unsigned char u_char;
typedef unsigned short u_short;
typedef unsigned short u_int16;
typedef unsigned long u_long;
typedef short int int16;
#define PF_TABLE_BITS 12
#define PF_TABLE_SZ_16 4096

#ifdef AE_OS_WIN
#include <Windows.h>
#endif

#include "entry.h"
#include "AE_Effect.h"
#include "AE_EffectCB.h"
#include "AE_Macros.h"
#include "Param_Utils.h"
#include "AE_EffectCBSuites.h"
#include "String_Utils.h"
#include "AE_GeneralPlug.h"
#include "AEFX_ChannelDepthTpl.h"
#include "AEGP_SuiteHandler.h"

#include "RigStrings.h"
#include "RigVersion.h"

// 参数编号。
// params[0] 是 AE 隐含的输入层参数（永远是 0 号），所以第一个可见参数是 1 号。
//   RIG_OPEN_EDITOR : 效果面板上的「打开编辑器」按钮（T0.3 起真正打开模态窗口）
//   RIG_VERSION     : 隐藏的版本号参数，关闭编辑器时 +1，让 AE 知道需要重渲染
enum
{
    RIG_INPUT = 0,
    RIG_OPEN_EDITOR,
    RIG_VERSION,
    RIG_NUM_PARAMS
};

// 参数在工程文件里的磁盘 ID，必须唯一且不能随意改。
enum
{
    RIG_OPEN_EDITOR_DISK_ID = 1,
    RIG_VERSION_DISK_ID,
};

extern "C"
{
DllExport PF_Err EffectMain(
    PF_Cmd cmd, PF_InData* in_data, PF_OutData* out_data, PF_ParamDef* params[], PF_LayerDef* output, void* extra);
}

#endif // RIG_PLUGIN_H
