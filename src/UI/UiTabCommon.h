#pragma once
// GAM/人物等 Tab 共用的轻量 include 集合(避免每个 Tab 复制半套 Core)。

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

#include "imgui.h"

#include "Core/GamFile.h"
#include "Core/ItemData.h"
#include "Core/TextCodec.h"
#include "UI/App.h"
#include "UI/AppCfgState.h"
#include "UI/AppGamState.h"
#include "UI/GamTabLogic.h"
#include "UI/UiAffixColor.h"
#include "UI/UiText.h"
