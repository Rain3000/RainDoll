#pragma once

// 插件版本的唯一来源。
//
// 重要背景：AE 在应用效果时会比较两个版本号，不一致就弹「效果版本不匹配」对话框：
//   1) 代码里 PF_Cmd_GLOBAL_SETUP 设置的 out_data->my_version（用下面的 RIG_*_VERSION 经
//      PF_VERSION 宏编码）；
//   2) DLL 里 PiPL 资源的 AE_Effect_Version（用下面的 RIG_PIPL_VERSION_NUMBER）。
//
// 所以改版本号时只改这个文件，两个数字必须同步：
//   - RigPlugin.h 会用 RIG_*_VERSION 生成 my_version；
//   - ae/RigPiPL.r 会用 RIG_PIPL_VERSION_NUMBER 填入 PiPL；
//   - RigPlugin.cpp 里有 static_assert 检查两者一致，忘记同步会直接编译失败。

#define RIG_MAJOR_VERSION 0
#define RIG_MINOR_VERSION 3
#define RIG_BUG_VERSION 1
#define RIG_STAGE_VERSION 0 // 0 = PF_Stage_DEVELOP
#define RIG_BUILD_VERSION 1

// AE 的 AE_Effect_Version 位编码（与 AE_Effect.h 的 PF_VERSION 宏算法一致）：
//   ((vers & 0x7) << 19) | ((subvers & 0xf) << 15) | ((bug & 0xf) << 11) |
//   ((stage & 0x3) << 9) | (build & 0x1ff)
// 当前版本 0.3.1 build 1 -> 0x18801 = 100353
#define RIG_PIPL_VERSION_NUMBER 100353
