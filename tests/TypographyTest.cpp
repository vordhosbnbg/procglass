#include "app/Typography.hpp"
#include <string_view>

int main() {
    // Rebuild the atlas just as the desktop does after releasing its renderer in the tray.
    for (float scale : {1.f, 1.5f}) {
        ImGui::CreateContext();
        auto& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.DisplaySize = {800, 600};
        io.DisplayFramebufferScale = {scale, scale};
        if (!procglass::loadDesktopFonts())
            return 1;
        unsigned char* pixels{};
        int width{}, height{};
        io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
        ImGui::NewFrame();
        ImGui::Begin("Font roles");
        auto* ui = ImGui::GetFont();
        if (std::string_view(ui->GetDebugName()) != "Inter" ||
            ImGui::CalcTextSize("iiii").x >= ImGui::CalcTextSize("WWWW").x)
            return 1;
        {
            procglass::ValueFont values;
            if (std::string_view(ImGui::GetFont()->GetDebugName()) != "Hack" ||
                ImGui::CalcTextSize("111.1 GiB").x != ImGui::CalcTextSize("888.8 GiB").x ||
                ImGui::CalcTextSize("iiii").x != ImGui::CalcTextSize("WWWW").x)
                return 1;
        }
        if (ImGui::GetFont() != ui)
            return 1;
        ImGui::End();
        ImGui::Render();
        ImGui::DestroyContext();
    }
}
