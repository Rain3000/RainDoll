/*
    RigPiPL.r —— Windows 版 AE 效果插件的 PiPL 资源模板。

    AE 在启动时扫描 Plug-ins 目录里的 .aex，读取 DLL 里嵌入的 "PiPL" 资源，
    据此把插件挂到「效果」菜单里。这个文件是 Mac 风格的资源描述，构建时由
    CMake 自动转换成 Windows 的 .rc（见 cmake/AeSdk.cmake）。

    需要和下面文件保持一致：
      ae/RigPlugin.cpp  -> PF_REGISTER_EFFECT_EXT2(...) 里的名称 / 匹配名 / 分类
      ae/RigStrings.cpp -> StrID_Name / StrID_Description
*/

#include "AEConfig.h"
#include "AE_EffectVers.h"
#include "RigVersion.h"

#ifndef AE_OS_WIN
#include <AE_General.r>
#endif

resource 'PiPL' (16000) {
    {   /* array properties: 13 elements */
        /* [1] 插件类型：效果插件 */
        Kind {
            AEEffect
        },
        /* [2] 效果菜单里显示的名字 */
        Name {
            "RainDoll"
        },
        /* [3] 效果菜单里的分类（AE 会生成 效果 > Rig 子菜单） */
        Category {
            "RainDoll"
        },
#ifdef AE_OS_WIN
    #if defined(AE_PROC_INTELx64)
        /* [4] x64 版 DLL 的入口函数 */
        CodeWin64X86 {"EffectMain"},
    #elif defined(AE_PROC_ARM64)
        CodeWinARM64 {"EffectMain"},
    #endif
#elif defined(AE_OS_MAC)
        CodeMacIntel64 {"EffectMain"},
        CodeMacARM64 {"EffectMain"},
#endif
        /* [6] PiPL 格式版本 */
        AE_PiPL_Version {
            2,
            0
        },
        /* [7] 编译时使用的 AE 插件 API 版本（由 SDK 头文件决定） */
        AE_Effect_Spec_Version {
            PF_PLUG_IN_VERSION,
            PF_PLUG_IN_SUBVERS
        },
        /* [8] 插件版本：必须和代码里 GlobalSetup 设置的 my_version 完全一致，
           否则 AE 会弹「效果版本不匹配」。数字来自 ae/RigVersion.h。 */
        AE_Effect_Version {
            RIG_PIPL_VERSION_NUMBER
        },
        /* [9] 一般信息标志 */
        AE_Effect_Info_Flags {
            0
        },
        /* [10] 全局输出标志：
           0x02000000 = PF_OutFlag_DEEP_COLOR_AWARE
           0x00000010 = PF_OutFlag_SEQUENCE_DATA_NEEDS_FLATTENING（变长文档在内存为非扁平结构）
           0x00000004 = PF_OutFlag_NON_PARAM_VARY（随 AE 时间轴时间变化输出动画帧，禁止 AE 缓存成单帧） */
        AE_Effect_Global_OutFlags {
            0x02000014
        },
        /* 必须和代码里 GlobalSetup 设置的 out_flags2 一致，否则 AE 会弹「全局出点标记不匹配」。
           0x40000000 = PF_OutFlag2_STRINGS_ARE_UTF8（字符串是 UTF-8）
           0x08000000 = PF_OutFlag2_SUPPORTS_THREADED_RENDERING（支持多帧渲染 MFR）
           0x00800000 = PF_OutFlag2_SUPPORTS_GET_FLATTENED_SEQUENCE_DATA（MFR 必需：扁平化副本）
           0x00001000 = PF_OutFlag2_FLOAT_COLOR_AWARE（支持 32bpc 浮点渲染）
           0x00000400 = PF_OutFlag2_SUPPORTS_SMART_RENDER（支持 SmartFX） */
        AE_Effect_Global_OutFlags_2 {
            0x48801400
        },
        /* [11] 匹配名：AE 内部唯一标识，不能改（改了以后旧工程里的效果会丢） */
        AE_Effect_Match_Name {
            "AERig"
        },
        /* [12] 固定值，官方模板要求 */
        AE_Reserved_Info {
            0
        },
        /* [13] 支持网址（暂空） */
        AE_Effect_Support_URL {
            ""
        }
    }
};
