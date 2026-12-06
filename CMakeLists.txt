cmake_minimum_required(VERSION 3.16)
project(PoqEditorImgui LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(POQ_ENABLE_LTCG "Enable whole-program optimization for Release builds" ON)

# ---------------------------------------------------------------------------
# imgui 源码目录（不随本仓库分发）。
# 配置时传入 -DIMGUI_DIR=<path>，目录应直接包含 imgui.h 和 backends/。
# ---------------------------------------------------------------------------
set(IMGUI_DIR "" CACHE PATH "Path to the Dear ImGui source directory")
if(NOT IMGUI_DIR OR NOT EXISTS "${IMGUI_DIR}/imgui.h")
    message(FATAL_ERROR
        "Dear ImGui was not found. Configure with -DIMGUI_DIR=<path-to-imgui>.")
endif()
message(STATUS "Using imgui at: ${IMGUI_DIR}")

# ---------------------------------------------------------------------------
# MSVC /MT 静态运行时:单文件 exe,零 VCRUNTIME DLL 依赖
# ---------------------------------------------------------------------------
if(MSVC)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    # MSBuild -j schedules projects; /MP also compiles files within each project in parallel.
    add_compile_options(/MP4)
endif()

# Unicode + Win7+ API(SetCurrentProcessExplicitAppUserModelID 等)
# NOMINMAX:避免 windows.h 的 min/max 宏与 std::min/std::max 冲突
add_compile_definitions(UNICODE _UNICODE _WIN32_WINNT=0x0A00 WINVER=0x0A00 NOMINMAX)
# 源文件全部 UTF-8
add_compile_options(/utf-8)

# ---------------------------------------------------------------------------
# 源文件
# ---------------------------------------------------------------------------
set(IMGUI_SOURCES
    ${IMGUI_DIR}/imgui.cpp
    ${IMGUI_DIR}/imgui_draw.cpp
    ${IMGUI_DIR}/imgui_tables.cpp
    ${IMGUI_DIR}/imgui_widgets.cpp
    ${IMGUI_DIR}/backends/imgui_impl_win32.cpp
    ${IMGUI_DIR}/backends/imgui_impl_dx11.cpp
)

# 发布日期使用两位年、月、日，帮助页和 PE 版本资源共用这组数值。
set(POQ_VER_BUILD 1)
set(POQ_VER_Y 26)
set(POQ_VER_M 12)
set(POQ_VER_D 03)
set(POQ_VER_STRING "${POQ_VER_Y}${POQ_VER_M}${POQ_VER_D}v${POQ_VER_BUILD}")
file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/generated")
configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/version.rc.in"
    "${CMAKE_CURRENT_BINARY_DIR}/generated/version.rc"
    @ONLY)
# 版本号头文件: 后缀 N(POQ_VER_BUILD) 的唯一来源, Help.cpp 与 PE 资源共用
configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/version.h.in"
    "${CMAKE_CURRENT_BINARY_DIR}/generated/Version.h"
    @ONLY)

# GAM catalogs are build inputs embedded in the exe, never runtime sidecar files.
set(GAM_CATALOG_INPUTS
    "${CMAKE_CURRENT_SOURCE_DIR}/data/gam_catalog.bin"
    "${CMAKE_CURRENT_SOURCE_DIR}/data/scene_catalog.bin"
    "${CMAKE_CURRENT_SOURCE_DIR}/data/item_names.bin")
foreach(CATALOG_INPUT IN LISTS GAM_CATALOG_INPUTS)
    if(NOT EXISTS "${CATALOG_INPUT}")
        message(FATAL_ERROR "Missing build-time GAM catalog: ${CATALOG_INPUT}")
    endif()
endforeach()
set_source_files_properties(catalogs.rc PROPERTIES OBJECT_DEPENDS "${GAM_CATALOG_INPUTS}")

# 共享 Core + Native(OBJECT 库: 只编一次, 链接进各 exe, 不产出 PoqCore.lib)
set(POQ_CORE_SOURCES
    src/Core/ItemData.cpp
    src/Core/TextCodec.cpp
    src/Core/OffsetsConfig.cpp
    src/Core/Json.cpp
    src/Core/JsonTemplate.cpp
    src/Core/GameModder.cpp
    src/Core/GameModderInternal.cpp
    src/Core/GameModderInject.cpp
    src/Core/GameModderCapture.cpp
    src/Core/GameModderTarget.cpp
    src/Core/GameModderClose.cpp
    src/Core/GameModderFields.cpp
    src/Core/GameModderAttrs.cpp
    src/Core/GmCmdUtil.cpp
    src/Core/GmCmdRemote.cpp
    src/Core/GmCmdCapture.cpp
    src/Core/Characters.cpp
    src/Core/SummonSteam.cpp
    src/Core/SummonSteamInternal.cpp
    src/Core/SummonSteamPatch.cpp
    src/Core/SummonScratch.cpp
    src/Core/Summon130.cpp
    src/Core/SaveAffixNode.cpp
    src/Core/UseFile.cpp
    src/Core/UseItem.cpp
    src/Core/GmCmd.cpp
    src/Core/GamFile.cpp
    src/Core/FileBackup.cpp
    src/Core/GamFileGInfo.cpp
    src/Core/GamFileAffix.cpp
    src/Core/GamFileAffixWrite.cpp
    src/Core/GamFileParse.cpp
    src/Core/GamFileSave.cpp
    src/Core/GamCatalog.cpp
    src/Native/ProcessMemory.cpp
    src/Native/ProcessMemoryDetail.cpp
    src/Native/ProcessMemoryEnum.cpp
)

add_library(PoqCore OBJECT ${POQ_CORE_SOURCES})
target_include_directories(PoqCore PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
if(MSVC)
    target_compile_options(PoqCore PRIVATE /W4 /permissive- /WX)
    target_compile_definitions(PoqCore PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()

set(PROJECT_SOURCES
    src/main.cpp
    src/Platform/Win32D3dBackend.cpp
    src/UI/UiText.cpp
    src/UI/NumericInput.cpp
    src/UI/UiBackupClose.cpp
    src/UI/DialogDirectories.cpp
    src/UI/App.cpp
    src/UI/CharacterTabLogic.cpp
    src/UI/ItemTabLogic.cpp
    src/UI/ItemTabPanels.cpp
    src/UI/CharTabPanel.cpp
    src/UI/GamTabLogic.cpp
    src/UI/GamTabToolbar.cpp
    src/UI/GamTabTree.cpp
    src/UI/GamTabEdit.cpp
    src/UI/TabChar.cpp
    src/UI/SummonTabData.cpp
    src/UI/SummonTabLogic.cpp
    src/UI/SummonTabPanel.cpp
    src/UI/GmTabLogic.cpp
    src/UI/GmTabPanel.cpp
    src/UI/MainWindowTopBar.cpp
    src/UI/MainWindowAuxTabs.cpp
    src/UI/TabGam.cpp
    src/UI/H2TabLogic.cpp
    src/UI/H2TabPanel.cpp
    src/UI/TabSave.cpp
    src/UI/TabSaveItem.cpp
    src/UI/TabSaveItemLogic.cpp
    src/UI/TabSaveItemTemplate.cpp
    src/UI/UiAffixColor.cpp
    src/UI/Help.cpp
    src/UI/MainWindow.cpp
)

set(PROJECT_HEADERS
    src/UI/App.h
    src/UI/AppGamState.h
    src/UI/AppCharState.h
    src/UI/AppCfgState.h
    src/UI/AppItemState.h
    src/UI/AppProcessState.h
    src/UI/AppSaveState.h
    src/UI/GamItemSelection.h
    src/UI/SummonTabState.h
    src/UI/TabSaveItemDetail.h
    src/UI/UiBackupClose.h
    src/UI/DialogDirectories.h
    src/UI/AppCommon.h
    src/UI/ApiChar.h
    src/UI/ApiSummon.h
    src/UI/ApiGm.h
    src/UI/ApiGam.h
    src/UI/ApiH2.h
    src/UI/ApiMain.h
    src/UI/UiText.h
    src/UI/NumericInput.h
    src/Core/ItemProperty.h
    src/Core/ItemData.h
  src/Core/TextCodec.h
    src/Core/OffsetsConfig.h
    src/Core/Json.h
    src/Core/JsonTemplate.h
    src/Core/GameModder.h
    src/Core/GameModderInternal.h
    src/Core/GmCmdInternal.h
    src/Core/Characters.h
    src/Core/SummonSteam.h
    src/Core/SummonSteamInternal.h
    src/Core/Summon130.h
    src/Core/SummonDisplayData.h
    src/Core/SaveAffixNode.h
    src/Core/SaveFileWrite.h
    src/Core/UseFile.h
    src/Core/UseFileInternal.h
    src/Core/UseItem.h
    src/Core/GmCmd.h
    src/Core/GamFile.h
    src/Core/GamCatalog.h
    src/Native/ProcessMemory.h
    src/Native/ProcessMemoryDetail.h
    src/Platform/Win32D3dBackend.h
)

# WIN32 子系统:无控制台窗口(WinMain 入口)
add_executable(PoqEditorImgui WIN32 ${IMGUI_SOURCES} ${PROJECT_SOURCES} ${PROJECT_HEADERS}
    app.rc catalogs.rc "${CMAKE_CURRENT_BINARY_DIR}/generated/version.rc")

# 离线回归工具 AffixRt(不进主 exe): 词条数组往返回归, 见 docs/20261027_affix_regression.md
# 构建: cmake --build build --config Release --target AffixRt
add_executable(AffixRt EXCLUDE_FROM_ALL src/Tools/AffixRt.cpp)
target_link_libraries(AffixRt PRIVATE PoqCore)
set_target_properties(AffixRt PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/tools")

add_executable(JsonRt EXCLUDE_FROM_ALL src/Tools/JsonRt.cpp)
target_link_libraries(JsonRt PRIVATE PoqCore)
set_target_properties(JsonRt PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/tools")

# 只读 .use 解析回归工具(不随主程序分发)。构建: --target UseCheck。
add_executable(UseCheck EXCLUDE_FROM_ALL src/Tools/UseCheck.cpp)
target_link_libraries(UseCheck PRIVATE PoqCore)
set_target_properties(UseCheck PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/tools")

# GAM 保存路径回归(等长/增删/清空/新增/故障重试), 不随主程序分发。
add_executable(GamSaveRt EXCLUDE_FROM_ALL src/Tools/GamSaveRt.cpp)
target_link_libraries(GamSaveRt PRIVATE PoqCore)
set_target_properties(GamSaveRt PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/tools")

add_executable(CharacterRt EXCLUDE_FROM_ALL src/Tools/CharacterRt.cpp)
target_link_libraries(CharacterRt PRIVATE PoqCore)
set_target_properties(CharacterRt PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/tools")
if(MSVC)
    target_compile_options(CharacterRt PRIVATE /W4 /WX)
endif()

# Exercise the actual editor handlers and tables without opening a game process.
set(EDITOR_RT_SOURCES ${PROJECT_SOURCES})
list(REMOVE_ITEM EDITOR_RT_SOURCES src/main.cpp src/Platform/Win32D3dBackend.cpp)
add_executable(EditorRt EXCLUDE_FROM_ALL
    src/Tools/EditorRt.cpp
    catalogs.rc
    ${EDITOR_RT_SOURCES}
    ${IMGUI_DIR}/imgui.cpp
    ${IMGUI_DIR}/imgui_draw.cpp
    ${IMGUI_DIR}/imgui_tables.cpp
    ${IMGUI_DIR}/imgui_widgets.cpp)
target_include_directories(EditorRt PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_BINARY_DIR}/generated
    ${IMGUI_DIR})
target_link_libraries(EditorRt PRIVATE PoqCore shell32 ole32 user32 gdi32)
set_target_properties(EditorRt PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/tools")
if(MSVC)
    target_compile_options(EditorRt PRIVATE /W4 /WX /permissive-)
    target_compile_definitions(EditorRt PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()

# GM output capture regression: synthetic memory transport only (no game process).
add_executable(GmCmdRt EXCLUDE_FROM_ALL
    src/Tools/GmCmdRt.cpp
    src/Core/GmCmdCapture.cpp
    src/Core/GmCmdUtil.cpp)
target_include_directories(GmCmdRt PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
set_target_properties(GmCmdRt PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/tools")
if(MSVC)
    target_compile_options(GmCmdRt PRIVATE /W4 /WX)
    target_compile_definitions(GmCmdRt PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()

if(CMAKE_SIZEOF_VOID_P EQUAL 4)
    # Execute the game's x86 capture code inside a disposable test process.
    add_executable(MemoryRt EXCLUDE_FROM_ALL src/Tools/MemoryRt.cpp)
    target_link_libraries(MemoryRt PRIVATE PoqCore shell32 ole32)
    if(MSVC)
        target_compile_options(MemoryRt PRIVATE /W4 /WX)
        target_compile_definitions(MemoryRt PRIVATE _CRT_SECURE_NO_WARNINGS)
    endif()
    set_target_properties(MemoryRt PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/tools")

    # Summon patch/session regression: Win32 target, disposable child process.
    add_executable(SummonRt EXCLUDE_FROM_ALL src/Tools/SummonRt.cpp)
    target_link_libraries(SummonRt PRIVATE PoqCore)
    if(MSVC)
        target_compile_options(SummonRt PRIVATE /W4 /WX)
        target_compile_definitions(SummonRt PRIVATE _CRT_SECURE_NO_WARNINGS)
    endif()
    set_target_properties(SummonRt PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/tools")
endif()

target_include_directories(PoqEditorImgui PRIVATE
    ${IMGUI_DIR}
    ${IMGUI_DIR}/backends
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_BINARY_DIR}/generated   # 生成的 Version.h(版本号唯一来源)
)

# DX11 / DXGI / d3dcompiler(Windows SDK)+ shell32(任务栏图标 API)
target_link_libraries(PoqEditorImgui PRIVATE
    PoqCore
    d3d11
    dxgi
    d3dcompiler
    shell32
    ole32
    user32
    gdi32
)

set_target_properties(PoqEditorImgui PROPERTIES
    WIN32_EXECUTABLE ON
    OUTPUT_NAME "PoqEditor"
)

# 我们的 app.rc 已内嵌 requireAdministrator manifest;禁用链接器自动生成的
# 默认 manifest,避免 CVT1100 资源重复(类型 MANIFEST 名称 1)。
if(MSVC)
    target_link_options(PoqEditorImgui PRIVATE /MANIFEST:NO)
    # 计划 P3(#19): 提高告警等级。/permissive- 收紧旧 MSVC 宽松行为。
    # 先只开 /W4 不加 /WX(告警不当错误), 便于逐步清理。
    # P3 #19: /W4 已清零后启用 /WX, 新告警即失败
    target_compile_options(PoqEditorImgui PRIVATE /W4 /permissive- /WX)
    if(POQ_ENABLE_LTCG)
        target_compile_options(PoqEditorImgui PRIVATE $<$<CONFIG:Release>:/GL>)
        target_link_options(PoqEditorImgui PRIVATE $<$<CONFIG:Release>:/LTCG>)
    endif()
    # C4996(_wfopen 等 CRT "不安全函数"提示)是 API 偏好而非缺陷, 项目按需选用 -> 关闭该类告警
    target_compile_definitions(PoqEditorImgui PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()
