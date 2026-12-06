#pragma once
// 秦殇物品修改器 —— 「存档修改」(.use 存档) tab 的跨文件声明。
// 本头只前置声明 App, 不含任何 Core 依赖: 调用方需要 App 定义时再 include "UI/App.h"。

namespace poq {

struct App;

// ---- TabSave.cpp: .use 存档人物属性 ----
void save_on_open(App& app);
void save_on_read(App& app);
void save_on_apply(App& app);
void render_save_tab(App& app);

// ---- TabSaveItem.cpp: .use 存档道具属性 ----
// 按当前选中队员重建道具下拉(打开存档/切换人物/改名后调用)。
void save_rebuild_item_lists(App& app);
void render_save_item_tab(App& app);

}  // namespace poq
