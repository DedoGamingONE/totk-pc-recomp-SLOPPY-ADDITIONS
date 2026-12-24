// The settings menu with a pad and a keyboard in the same moment: Dear ImGui 1.91.9 stops the game there without the two
// lines from ocornut/imgui#8525 in our copy (imgui.cpp, NavUpdateWindowing). No window, no graphics card.
// clang++ -std=c++20 -Iruntime/third_party/imgui tests/menu_pad_keyboard_test.cpp runtime/third_party/imgui/imgui{,_draw,_tables,_widgets}.cpp
#include "imgui.h"
#include <stdio.h>

static void frame() {
    ImGui::NewFrame();
    ImGui::Begin("menu");
    ImGui::Button("a"), ImGui::Button("b");
    ImGui::End();
    ImGui::EndFrame();
}
int main() {
    ImGui::CreateContext();
    ImGuiIO &io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;
    io.BackendFlags |= ImGuiBackendFlags_HasGamepad;
    io.DisplaySize = ImVec2(1280, 720), io.DeltaTime = 1 / 60.f;
    unsigned char *pixels;
    int w, h;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &w, &h);
    static const ImGuiKey keys[] = {ImGuiKey_DownArrow, ImGuiKey_LeftAlt, ImGuiKey_Tab, ImGuiKey_Enter, ImGuiKey_A};
    for (ImGuiKey key : keys)
        for (int gap = 0; gap < 4; gap++) {   // frames between the pad's button and the key
            for (int i = 0; i < 3; i++) frame();
            io.AddKeyEvent(ImGuiKey_GamepadFaceLeft, true);
            for (int i = 0; i < gap; i++) frame();
            io.AddKeyEvent(key, true), frame(), frame();
            io.AddKeyEvent(key, false), frame();
            io.AddKeyEvent(ImGuiKey_GamepadFaceLeft, false), frame();
        }
    ImGui::DestroyContext();
    puts("menu: pad and keyboard together passed");
}
