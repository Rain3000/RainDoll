// Rig.aex 冒烟测试。
//
// 不启动 After Effects，直接检查编译出来的插件二进制：
//   1. 能被 Windows 当成 DLL 加载；
//   2. 导出了 AE 需要的入口函数（PluginDataEntryFunction2 / EffectMain）；
//   3. 嵌入了 PiPL 资源（AE 靠它把插件放进「效果」菜单）；
//   4. 调用插件信息入口时，返回的名称 / 分类 / 匹配名 / 版本都符合预期。
//
// 返回值：0 = 全部通过，1 = 有失败项。

#include <windows.h>

#include <cstdio>
#include <cstring>

#include "AEConfig.h"
#include "A.h"
#include "AE_PluginData.h"
// 需要 AE_Effect.h 里的 PF_AE_PLUG_IN_VERSION / PF_AE_PLUG_IN_SUBVERS
// 来校验插件上报的 API 版本；这里只是编译期常量，不会链接 AE 的任何库。
#include "AE_Effect.h"

namespace
{
struct PluginInfo
{
    bool called = false;
    char name[256] = {};
    char matchName[256] = {};
    char category[256] = {};
    char entryPoint[256] = {};
    char supportUrl[256] = {};
    A_long kind = 0;
    A_long apiMajor = 0;
    A_long apiMinor = 0;
    A_long reserved = 0;
};

PluginInfo g_info;
int g_failures = 0;

void CopyAscii(char* dst, size_t dstSize, const A_u_char* src)
{
    if (dstSize == 0)
    {
        return;
    }
    dst[0] = '\0';
    if (src != nullptr)
    {
        std::snprintf(dst, dstSize, "%s", reinterpret_cast<const char*>(src));
    }
}

A_Err OnPluginData(PF_PluginDataPtr /*inPtr*/,
                   const A_u_char* inNamePtr,
                   const A_u_char* inMatchNamePtr,
                   const A_u_char* inCategoryPtr,
                   const A_u_char* inEntryPointNamePtr,
                   A_long inKind,
                   A_long inApiVersionMajor,
                   A_long inApiVersionMinor,
                   A_long inReservedInfo,
                   const A_u_char* inSupportURLPtr)
{
    g_info.called = true;
    CopyAscii(g_info.name, sizeof(g_info.name), inNamePtr);
    CopyAscii(g_info.matchName, sizeof(g_info.matchName), inMatchNamePtr);
    CopyAscii(g_info.category, sizeof(g_info.category), inCategoryPtr);
    CopyAscii(g_info.entryPoint, sizeof(g_info.entryPoint), inEntryPointNamePtr);
    CopyAscii(g_info.supportUrl, sizeof(g_info.supportUrl), inSupportURLPtr);
    g_info.kind = inKind;
    g_info.apiMajor = inApiVersionMajor;
    g_info.apiMinor = inApiVersionMinor;
    g_info.reserved = inReservedInfo;
    return A_Err_NONE;
}

void Check(bool condition, const char* description)
{
    std::printf("[%s] %s\n", condition ? "PASS" : "FAIL", description);
    if (!condition)
    {
        ++g_failures;
    }
}

struct ResourceSearch
{
    bool found = false;
    DWORD largestSize = 0;
};

BOOL CALLBACK EnumResourceTypesProc(HMODULE /*module*/, LPWSTR type, LONG_PTR param)

{
    auto* search = reinterpret_cast<ResourceSearch*>(param);
    if (type != nullptr && _wcsicmp(type, L"PiPL") == 0)
    {
        search->found = true;
        return FALSE; // 找到即可，停止枚举
    }
    return TRUE;
}

BOOL CALLBACK EnumResourceNamesProc(HMODULE module, LPCWSTR type, LPWSTR name, LONG_PTR param)
{
    auto* search = reinterpret_cast<ResourceSearch*>(param);
    HRSRC resource = FindResourceW(module, name, type);
    if (resource != nullptr)
    {
        const DWORD size = SizeofResource(module, resource);
        if (size > search->largestSize)
        {
            search->largestSize = size;
        }
    }
    return TRUE;
}

bool HasPiplResource(HMODULE module, DWORD* sizeOut)
{
    ResourceSearch search;
    EnumResourceTypesW(module, EnumResourceTypesProc, reinterpret_cast<LONG_PTR>(&search));
    if (search.found)
    {
        EnumResourceNamesW(module, L"PiPL", EnumResourceNamesProc, reinterpret_cast<LONG_PTR>(&search));
    }
    if (sizeOut != nullptr)
    {
        *sizeOut = search.largestSize;
    }
    return search.found;
}
} // namespace

int main(int argc, char** argv)
{
    if (argc < 2)
    {
        std::printf("用法: RigPluginSmoke <Rig.aex 路径>\n");
        return 1;
    }

    std::printf("检查插件: %s\n\n", argv[1]);

    HMODULE module = LoadLibraryA(argv[1]);
    if (module == nullptr)
    {
        std::printf("[FAIL] 无法加载插件 DLL（GetLastError = %lu）\n", GetLastError());
        return 1;
    }

    Check(true, "Rig.aex 能作为 DLL 加载");

    auto pluginDataEntry = reinterpret_cast<PluginDataEntryFunction2Ptr>(
        GetProcAddress(module, "PluginDataEntryFunction2"));
    Check(pluginDataEntry != nullptr, "导出 PluginDataEntryFunction2");

    auto effectMain = GetProcAddress(module, "EffectMain");
    Check(effectMain != nullptr, "导出 EffectMain");

    DWORD piplSize = 0;
    const bool hasPipl = HasPiplResource(module, &piplSize);
    Check(hasPipl, "嵌入 PiPL 资源");
    if (hasPipl)
    {
        std::printf("       PiPL 资源大小: %lu 字节\n", piplSize);
        Check(piplSize > 200, "PiPL 资源大小合理");
    }

    if (pluginDataEntry != nullptr)
    {
        const A_Err err = pluginDataEntry(nullptr, &OnPluginData, nullptr, "After Effects", "26.2.1");
        Check(err == A_Err_NONE, "插件信息入口调用成功");
        Check(g_info.called, "插件回调被调用");
        Check(std::strcmp(g_info.name, "RainDoll") == 0, "效果名称为 RainDoll");
        Check(std::strcmp(g_info.category, "RainDoll") == 0, "效果分类为 RainDoll");
        Check(std::strcmp(g_info.matchName, "AERig") == 0, "匹配名为 AERig");
        Check(std::strcmp(g_info.entryPoint, "EffectMain") == 0, "入口函数名为 EffectMain");
        Check(g_info.kind == 0x65464B54 /* 'eFKT' */, "插件类型为效果插件(eFKT)");
        Check(g_info.apiMajor == PF_AE_PLUG_IN_VERSION, "插件 API 主版本与 SDK 一致");
        Check(g_info.apiMinor == PF_AE_PLUG_IN_SUBVERS, "插件 API 次版本与 SDK 一致");
        Check(g_info.reserved == 8 /* AE_RESERVED_INFO */, "Reserved Info 为模板要求的值");

        std::printf("\n插件信息: 名称=\"%s\" 分类=\"%s\" 匹配名=\"%s\" 入口=\"%s\" API=%d.%d\n",
                    g_info.name,
                    g_info.category,
                    g_info.matchName,
                    g_info.entryPoint,
                    static_cast<int>(g_info.apiMajor),
                    static_cast<int>(g_info.apiMinor));
    }

    if (g_failures > 0)
    {
        std::printf("\n结果: %d 项失败\n", g_failures);
        return 1;
    }

    std::printf("\n结果: 全部通过\n");
    return 0;
}
