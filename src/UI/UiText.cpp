// 秦殇物品修改器 (PoqEditor) —— 文本/工具/基础设施
// (#18 自 src/main.cpp 机械拆分, 代码逐字节搬移, 逻辑未改动。)。

#include <windows.h>

#include <commdlg.h>
#include <shobjidl.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

#include "UI/App.h"
#include <wrl/client.h>

namespace poq {

// ============================================================================
// 工具函数
// ============================================================================
std::string trim(const std::string& s) {
  size_t a = s.find_first_not_of(" \t\r\n");
  if (a == std::string::npos) return "";
  size_t b = s.find_last_not_of(" \t\r\n");
  return s.substr(a, b - a + 1);
}

std::string to_lower(const std::string& s) {
  std::string out = s;
  for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return out;
}

std::string wide_to_utf8(const std::wstring& w) {
  if (w.empty()) return "";
  int len = ::WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0,
                                  nullptr, nullptr);
  if (len <= 0) return "";
  std::string out(static_cast<size_t>(len), '\0');
  ::WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), &out[0], len, nullptr,
                        nullptr);
  return out;
}

std::wstring utf8_to_wide(const std::string& s) {
  if (s.empty()) return L"";
  int len = ::MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
  if (len <= 0) return L"";
  std::wstring out(static_cast<size_t>(len), L'\0');
  ::MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), &out[0], len);
  return out;
}

std::wstring app_dir_w() {
  wchar_t self[MAX_PATH]{};
  ::GetModuleFileNameW(nullptr, self, MAX_PATH);
  std::wstring p(self);
  size_t pos = p.find_last_of(L"\\/");
  return pos == std::wstring::npos ? L"." : p.substr(0, pos);
}

std::vector<MessageBoxMsg> g_msgbox_queue;

void msg_box(const std::string& title, const std::string& text, UINT type) {
  g_msgbox_queue.push_back(MessageBoxMsg{title, text, static_cast<int>(type), {}});
}

// 三选一询问框: 回调 0=全部复制 1=只复制属性(不动名字/别名/类型) 2=取消复制。
void msg_box_ask(const std::string& title, const std::string& text, std::function<void(int)> on) {
  g_msgbox_queue.push_back(
      MessageBoxMsg{title, text, static_cast<int>(MB_ICONQUESTION), std::move(on), {}, {}, {}});
}

// 三选一询问框(自定义按钮文字)。
void msg_box_ask_ex(const std::string& title, const std::string& text, const char* b0,
                    const char* b1, const char* b2, std::function<void(int)> on) {
  MessageBoxMsg m;
  m.title = title;
  m.text = text;
  m.type = static_cast<int>(MB_ICONQUESTION);
  m.on_answer = std::move(on);
  m.b0 = b0 ? b0 : "";
  m.b1 = b1 ? b1 : "";
  m.b2 = b2 ? b2 : "";
  g_msgbox_queue.push_back(std::move(m));
}

// P5 收敛: 三处"名字/别名/类型要不要一起"询问框的公共管线(见 UiText.h)。
void ask_include_ident(App& app, const char* title, const std::string& body, const char* tail,
                       const char* cancel_msg,
                       const std::function<void(bool with_ident)>& on_choice) {
  std::string q = body + "\n\n" + tail;
  App* ap = &app;
  msg_box_ask(title, q, [ap, cancel_msg, on_choice](int choice) {
    if (choice == 2) {
      ap->set_status(cancel_msg);
      return;
    }
    on_choice(choice == 0);
  });
}

namespace {

class DialogComScope {
public:
  DialogComScope()
      : result_(::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE)) {}
  ~DialogComScope() {
    if (SUCCEEDED(result_)) {
      ::CoUninitialize();
    }
  }
  HRESULT result() const { return result_; }

private:
  HRESULT result_;
};

bool check_dialog_result(HRESULT result, const char* action, const std::wstring& directory) {
  if (SUCCEEDED(result)) {
    return true;
  }
  char error_code[16]{};
  std::snprintf(error_code, sizeof(error_code), "0x%08lX", static_cast<unsigned long>(result));
  msg_box("打开窗口失败",
          std::string(action) + "\n目录：" + wide_to_utf8(directory) + "\n系统错误：" + error_code,
          MB_ICONERROR);
  return false;
}

std::wstring pick_path_dialog(const std::wstring& directory, const wchar_t* filter,
                              bool pick_folder) {
  auto folder_path = std::filesystem::path(directory);
  folder_path.make_preferred();
  const std::wstring native_directory = folder_path.wstring();
  const DialogComScope com;
  if (!check_dialog_result(com.result(), "无法准备文件选择窗口。", native_directory)) {
    return L"";
  }
  Microsoft::WRL::ComPtr<IFileOpenDialog> dialog;
  if (!check_dialog_result(
          ::CoCreateInstance(__uuidof(FileOpenDialog), nullptr, CLSCTX_INPROC_SERVER,
                             IID_PPV_ARGS(dialog.GetAddressOf())),
          "无法创建文件选择窗口。", native_directory)) {
    return L"";
  }
  FILEOPENDIALOGOPTIONS options = 0;
  if (!check_dialog_result(dialog->GetOptions(&options), "无法读取窗口选项。", native_directory)) {
    return L"";
  }
  options |= FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST | FOS_NOCHANGEDIR | FOS_DONTADDTORECENT;
  options |= pick_folder ? FOS_PICKFOLDERS : FOS_FILEMUSTEXIST;
  if (!check_dialog_result(dialog->SetOptions(options), "无法设置窗口选项。", native_directory)) {
    return L"";
  }

  std::vector<COMDLG_FILTERSPEC> filters;
  if (!pick_folder && filter != nullptr) {
    const wchar_t* current = filter;
    while (*current != L'\0') {
      const wchar_t* label = current;
      current += std::wcslen(current) + 1;
      if (*current == L'\0') {
        break;
      }
      filters.push_back({label, current});
      current += std::wcslen(current) + 1;
    }
    if (!filters.empty() &&
        !check_dialog_result(
            dialog->SetFileTypes(static_cast<UINT>(filters.size()), filters.data()),
            "无法设置文件类型筛选。", native_directory)) {
      return L"";
    }
  }

  Microsoft::WRL::ComPtr<IShellItem> folder;
  if (!check_dialog_result(::SHCreateItemFromParsingName(native_directory.c_str(), nullptr,
                                                         IID_PPV_ARGS(folder.GetAddressOf())),
                           "无法打开指定目录。", native_directory)) {
    return L"";
  }
  // SetFolder overrides the shell's remembered MRU; SetDefaultFolder would not.
  if (!check_dialog_result(dialog->SetFolder(folder.Get()), "无法定位文件目录。",
                           native_directory)) {
    return L"";
  }
  const HRESULT show_result = dialog->Show(::GetActiveWindow());
  if (show_result == HRESULT_FROM_WIN32(ERROR_CANCELLED)) {
    return L"";
  }
  if (!check_dialog_result(show_result, "无法显示文件选择窗口。", native_directory)) {
    return L"";
  }
  Microsoft::WRL::ComPtr<IShellItem> selection;
  if (!check_dialog_result(dialog->GetResult(selection.GetAddressOf()), "无法取得所选文件。",
                           native_directory)) {
    return L"";
  }
  PWSTR path = nullptr;
  if (!check_dialog_result(selection->GetDisplayName(SIGDN_FILESYSPATH, &path),
                           "无法读取所选文件路径。", native_directory)) {
    return L"";
  }
  const std::wstring result(path);
  ::CoTaskMemFree(path);
  return result;
}

}  // namespace

std::string open_file_dialog(const std::wstring& dir, const wchar_t* filter) {
  return wide_to_utf8(pick_path_dialog(dir, filter, false));
}

std::wstring open_folder_dialog(const std::wstring& dir) {
  return pick_path_dialog(dir, nullptr, true);
}

std::string save_file_dialog(const std::wstring& dir, const wchar_t* filter) {
  wchar_t buf[1024]{};
  OPENFILENAMEW ofn{};
  ofn.lStructSize = sizeof(ofn);
  ofn.lpstrFilter = filter;
  ofn.lpstrFile = buf;
  ofn.nMaxFile = 1024;
  ofn.lpstrInitialDir = dir.c_str();
  ofn.lpstrDefExt = L"json";
  ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
  if (::GetSaveFileNameW(&ofn)) return wide_to_utf8(buf);
  return "";
}

std::string hex8(uintptr_t a) {
  char b[32];
  std::snprintf(b, sizeof(b), "%08llX", static_cast<unsigned long long>(a));
  return b;
}

std::string hex_str(uint32_t v) {
  char b[32];
  std::snprintf(b, sizeof(b), "0x%X", static_cast<unsigned>(v));
  return b;
}

bool is_hex(char c) {
  return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

// 非调试模式下去掉消息里的内存地址(0x...),只保留动作结果文本。
std::string sanitize(const std::string& msg, bool debug) {
  if (debug) return msg;
  std::string out;
  size_t i = 0;
  while (i < msg.size()) {
    // 去掉 "@ 0x12345678:"(含前导 @ 与随后的冒号)
    if (msg[i] == '@') {
      size_t j = i + 1;
      while (j < msg.size() && msg[j] == ' ') ++j;
      if (j + 1 < msg.size() && msg[j] == '0' && (msg[j + 1] == 'x' || msg[j + 1] == 'X')) {
        size_t k = j + 2;
        while (k < msg.size() && is_hex(msg[k])) ++k;
        if (k > j + 2) {
          if (k < msg.size() && msg[k] == ':') ++k;
          i = k;
          continue;
        }
      }
    }
    // 去掉独立的 "0x1234"(>=4 位十六进制)
    if (msg[i] == '0' && i + 1 < msg.size() && (msg[i + 1] == 'x' || msg[i + 1] == 'X')) {
      size_t k = i + 2;
      while (k < msg.size() && is_hex(msg[k])) ++k;
      if (k - (i + 2) >= 4) {
        i = k;
        continue;
      }
    }
    out.push_back(msg[i]);
    ++i;
  }
  // 清理残留的多余空格
  std::string r;
  bool prev_space = false;
  for (char c : out) {
    if (c == ' ') {
      if (!prev_space) r += c;
      prev_space = true;
    } else {
      r += c;
      prev_space = false;
    }
  }
  return trim(r);
}

// 浮点值显示:整数去 .0,否则原样。
std::string format_value(float v) {
  if (v == static_cast<float>(static_cast<int>(v))) return std::to_string(static_cast<int>(v));
  char b[64];
  std::snprintf(b, sizeof(b), "%g", static_cast<double>(v));
  return b;
}

std::string format_hex_dump(uintptr_t base_addr, const std::vector<unsigned char>& data) {
  std::string out;
  char line[64];
  for (size_t i = 0; i < data.size(); i += 16) {
    std::snprintf(line, sizeof(line), "%08llX: ", static_cast<unsigned long long>(base_addr + i));
    out += line;
    size_t n = std::min<size_t>(16, data.size() - i);
    for (size_t j = 0; j < n; ++j) {
      std::snprintf(line, sizeof(line), "%02X ", data[i + j]);
      out += line;
    }
    out += "\n";
  }
  return out;
}

std::vector<unsigned char> parse_hex_dump(const std::string& text) {
  std::vector<unsigned char> bytes;
  std::string line;
  for (size_t i = 0; i <= text.size(); ++i) {
    char c = (i < text.size()) ? text[i] : '\n';
    if (c == '\r') continue;
    if (c != '\n') {
      line.push_back(c);
      continue;
    }
    // 处理一行
    std::string t = trim(line);
    line.clear();
    if (t.empty()) continue;
    size_t colon = t.find(':');
    if (colon != std::string::npos) t = trim(t.substr(colon + 1));
    // 按空白切 token
    size_t a = 0;
    while (a < t.size()) {
      while (a < t.size() && (t[a] == ' ' || t[a] == '\t')) ++a;
      size_t b = a;
      while (b < t.size() && t[b] != ' ' && t[b] != '\t') ++b;
      if (b > a) {
        std::string tok = t.substr(a, b - a);
        if (tok.size() == 2) {
          char* end = nullptr;
          unsigned long v = std::strtoul(tok.c_str(), &end, 16);
          if (end == tok.c_str() + 2) bytes.push_back(static_cast<unsigned char>(v));
        }
      }
      a = b;
    }
  }
  return bytes;
}

}  // namespace poq
