#include "UI/NumericInput.h"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>

#include "imgui.h"

namespace poq {
namespace {

int64_t read_step_value(const char* buffer, int64_t minimum, int64_t maximum, int64_t default_value,
                        IntegerTextFormat format) {
  char* end = nullptr;
  errno = 0;
  const long long parsed =
      std::strtoll(buffer, &end, format == IntegerTextFormat::Hexadecimal ? 16 : 10);
  const bool has_number = end != buffer;
  while (*end == ' ' || *end == '\t' || *end == '\r' || *end == '\n') {
    ++end;
  }
  const bool valid = has_number && *end == '\0' && errno != ERANGE;
  return std::clamp(valid ? static_cast<int64_t>(parsed) : default_value, minimum, maximum);
}

void step_integer_text(char* buffer, size_t buffer_size, int64_t minimum, int64_t maximum,
                       int64_t default_value, IntegerTextFormat format, bool increment) {
  const int64_t current = read_step_value(buffer, minimum, maximum, default_value, format);
  const int64_t step = ImGui::GetIO().KeyCtrl ? 100 : 1;
  const int64_t next = increment ? (current > maximum - step ? maximum : current + step)
                                 : (current < minimum + step ? minimum : current - step);
  if (format == IntegerTextFormat::Hexadecimal) {
    std::snprintf(buffer, buffer_size, "0x%llX", static_cast<unsigned long long>(next));
  } else {
    std::snprintf(buffer, buffer_size, "%lld", static_cast<long long>(next));
  }
}

}  // namespace

bool input_integer_text(const char* label, char* buffer, size_t buffer_size, int64_t minimum,
                        int64_t maximum, int64_t default_value, IntegerTextFormat format,
                        bool* submitted) {
  const float button_size = ImGui::GetFrameHeight();
  const float inner_spacing = ImGui::GetStyle().ItemInnerSpacing.x;
  const float input_width =
      (std::max)(1.0f, ImGui::CalcItemWidth() - (button_size + inner_spacing) * 2);
  ImGui::BeginGroup();
  ImGui::PushID(label);
  ImGui::SetNextItemWidth(input_width);
  ImGuiInputTextFlags flags = ImGuiInputTextFlags_AutoSelectAll;
  if (format == IntegerTextFormat::Decimal) {
    flags |= ImGuiInputTextFlags_CharsDecimal;
  }
  if (submitted != nullptr) {
    flags |= ImGuiInputTextFlags_EnterReturnsTrue;
  }
  const bool input_result = ImGui::InputText("##value", buffer, buffer_size, flags);
  bool changed = ImGui::IsItemEdited();
  if (submitted != nullptr) {
    *submitted = input_result;
  }

  const float vertical_padding = ImGui::GetStyle().FramePadding.y;
  ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(vertical_padding, vertical_padding));
  ImGui::PushItemFlag(ImGuiItemFlags_ButtonRepeat, true);
  ImGui::SameLine(0, inner_spacing);
  if (ImGui::Button("-", ImVec2(button_size, button_size))) {
    step_integer_text(buffer, buffer_size, minimum, maximum, default_value, format, false);
    changed = true;
  }
  ImGui::SameLine(0, inner_spacing);
  if (ImGui::Button("+", ImVec2(button_size, button_size))) {
    step_integer_text(buffer, buffer_size, minimum, maximum, default_value, format, true);
    changed = true;
  }
  ImGui::PopItemFlag();
  ImGui::PopStyleVar();
  ImGui::PopID();
  ImGui::EndGroup();
  return changed;
}

}  // namespace poq
