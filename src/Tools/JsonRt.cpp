// JsonRt —— json::parse / write 往返与模板旧键兼容离线自检(不进主 exe)。

#include <windows.h>

#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>

#include "Core/Json.h"
#include "Core/JsonTemplate.h"
#include "Core/OffsetsConfig.h"

namespace {

struct Case {
  const char* name;
  const char* input;
};

bool run_case(const Case& c) {
  try {
    json::Value v = json::parse(c.input);
    std::string out = json::write(v, false);
    json::Value v2 = json::parse(out);
    std::string out2 = json::write(v2, false);
    if (out != out2) {
      std::printf("[FAIL] %s: round-trip mismatch\n", c.name);
      return false;
    }
    std::printf("[OK] %s\n", c.name);
    return true;
  } catch (const std::exception& ex) {
    std::printf("[FAIL] %s: %s\n", c.name, ex.what());
    return false;
  }
}

// 旧模板键(武器名字/武器ID/武器等级)要落到改名后的字段(道具名字/道具ID/道具等级)。
bool run_template_alias_case() {
  char temp_dir[MAX_PATH] = {0};
  if (::GetTempPathA(MAX_PATH, temp_dir) == 0) {
    std::printf("[FAIL] template-alias: GetTempPath\n");
    return false;
  }
  const std::string path = std::string(temp_dir) + "poq_jsonrt_legacy_template.json";
  {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) {
      std::printf("[FAIL] template-alias: cannot write %s\n", path.c_str());
      return false;
    }
    out << R"({"武器名字":"长剑","武器别名":"changjian","武器ID":123,"武器等级":8,)"
        << R"("属性列表":[]})";
  }
  bool ok = true;
  try {
    const poq::TemplateLoadResult result =
        poq::JsonTemplate::load(path, poq::OffsetsConfig::default_mode().basic_fields);
    const auto name_it = result.basic_strings.find("道具名字");
    const auto alias_it = result.basic_strings.find("道具别名");
    const auto id_it = result.basic_values.find("道具ID");
    const auto level_it = result.basic_values.find("道具等级");
    ok = name_it != result.basic_strings.end() && name_it->second == "长剑" &&
         alias_it != result.basic_strings.end() && alias_it->second == "changjian" &&
         id_it != result.basic_values.end() && id_it->second == 123 &&
         level_it != result.basic_values.end() && level_it->second == 8;
    if (!ok) {
      std::printf("[FAIL] template-alias: name=%s alias=%s id=%d level=%d\n",
                  name_it == result.basic_strings.end() ? "<none>" : name_it->second.c_str(),
                  alias_it == result.basic_strings.end() ? "<none>" : alias_it->second.c_str(),
                  id_it == result.basic_values.end() ? -1 : id_it->second,
                  level_it == result.basic_values.end() ? -1 : level_it->second);
    }
  } catch (const std::exception& ex) {
    std::printf("[FAIL] template-alias: %s\n", ex.what());
    ok = false;
  }
  ::DeleteFileA(path.c_str());
  if (ok) std::printf("[OK] template-alias (武器名字/武器ID/武器等级 -> 道具*)\n");
  return ok;
}

}  // namespace

int main() {
  static const Case k_cases[] = {
      {"null", "null"},
      {"bool", "true"},
      {"int", "42"},
      {"float", "3.14"},
      {"string", "\"hello\""},
      {"array", "[1,2,3]"},
      {"object", "{\"a\":1,\"b\":[false]}"},
      {"unicode", "\"\\u4e2d\""},
  };
  int fail = 0;
  for (const Case& c : k_cases) {
    if (!run_case(c)) ++fail;
  }
  if (!run_template_alias_case()) ++fail;
  if (fail) {
    std::printf("JsonRt: %d failed\n", fail);
    return 1;
  }
  std::printf("JsonRt: all %zu cases passed\n", sizeof(k_cases) / sizeof(k_cases[0]));
  return 0;
}
