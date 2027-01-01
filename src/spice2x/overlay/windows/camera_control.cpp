#include "camera_control.h"

#if SPICE64 && !SPICE_XP

#include <games/io.h>
#include <strmif.h>

#include "games/iidx/camera.h"
#include "games/iidx/local_camera.h"
#include "external/imgui/imgui_internal.h"
#include "misc/eamuse.h"
#include "util/utils.h"
#include "util/fileutils.h"
#include "util/logging.h"
#include "overlay/imgui/extensions.h"
#include "misc/clipboard.h"

using namespace games::iidx;

namespace overlay::windows {

    CameraControl::CameraControl(SpiceOverlay *overlay) : Window(overlay) {
        this->title = "IIDX Camera Control";
        this->flags |= ImGuiWindowFlags_AlwaysAutoResize;
        this->init_pos = overlay::apply_scaling_to_vector(40, 40);
        this->toggle_button = games::OverlayButtons::ToggleCameraControl;
    }

    CameraControl::~CameraControl() {
    }

    void CameraControl::build_content() {
        if (!CAMERA_READY) {
            ImGui::TextColored(ImVec4(1.f, 1.f, 0.f, 1.f), "%s", "Camera not ready");
            return;
        }

        // camera combo box
        auto numCameras = LOCAL_CAMERA_LIST.size();

        if (numCameras == 0) {
            return;
        }

        IIDXLocalCamera *selectedCamera = LOCAL_CAMERA_LIST.at(m_selectedCameraIndex);
        auto selectedCameraChanged = ImGui::BeginCombo(
            "Source", selectedCamera->GetName().c_str()
        );

        if (selectedCameraChanged) {
            for (size_t i = 0; i < numCameras; i++) {
                IIDXLocalCamera *cameraItem = LOCAL_CAMERA_LIST.at(i);
                const bool is_selected = (m_selectedCameraIndex == (int) i);
                if (ImGui::Selectable(cameraItem->GetName().c_str(), is_selected)) {
                    m_selectedCameraIndex = i;
                }

                if (is_selected) {
                    ImGui::SetItemDefaultFocus();
                }
            }
            ImGui::EndCombo();
        }

        selectedCamera = LOCAL_CAMERA_LIST.at(m_selectedCameraIndex);

        ImGui::AlignTextToFramePadding();
        if (selectedCamera->GetFriendlyName().length() < 22) {
            ImGui::Text("%s", selectedCamera->GetFriendlyName().c_str());
        } else {
            ImGui::Text("%.19s...", selectedCamera->GetFriendlyName().c_str());
        }
        ImGui::SameLine();
        ImGui::HelpMarker(selectedCamera->GetSymLink().c_str());
        ImGui::SameLine();
        if (ImGui::Button("Copy")) {
            const auto s = selectedCamera->GetFriendlyName() + "\n" + selectedCamera->GetSymLink();
            clipboard::copy_text(s);
        }

        // Render parameters
        ImGui::Separator();
        ImGui::Text("Rendering");

        // Media Type Selector
        int selectedMediaTypeIndex = selectedCamera->GetSelectedMediaTypeIndex();
        auto numMediaTypes = selectedCamera->m_mediaTypeInfos.size();

        if (numMediaTypes == 0) {
            ImGui::TextColored(ImVec4(1.f, 1.f, 0.f, 1.f), "%s", "No supported media types");
            return;
        }

        auto selectedMediaTypeIndexChanged = ImGui::BeginCombo(
            "Media Type", selectedCamera->m_mediaTypeInfos.at(selectedMediaTypeIndex).description.c_str()
        );

        if (selectedMediaTypeIndexChanged) {
            for (size_t i = 0; i < numMediaTypes; i++) {
                const bool is_selected = (selectedMediaTypeIndex == (int) i);
                if (ImGui::Selectable(selectedCamera->m_mediaTypeInfos.at(i).description.c_str(), is_selected)) {
                    selectedMediaTypeIndex = i;
                }

                if (is_selected) {
                    ImGui::SetItemDefaultFocus();
                }
            }
            ImGui::EndCombo();
        }

        if (selectedMediaTypeIndexChanged && selectedMediaTypeIndex != selectedCamera->GetSelectedMediaTypeIndex()) {
            selectedCamera->m_useAutoMediaType = false;
            selectedCamera->RequestMediaType(selectedCamera->m_mediaTypeInfos.at(selectedMediaTypeIndex).p_mediaType);
        }

        // Auto media type
        bool isAutoMediaType = selectedCamera->m_useAutoMediaType;
        ImGui::SameLine(300);
        if (ImGui::Checkbox("Auto##MediaType", &isAutoMediaType)) {
            selectedCamera->m_useAutoMediaType = isAutoMediaType;
            if (isAutoMediaType) {
                selectedCamera->RequestMediaType(selectedCamera->m_pAutoMediaType);
            }
        }

        // Draw mode
        const auto drawMode = selectedCamera->m_drawMode.load();
        int selectedDrawModeIndex = drawMode;
        if (ImGui::BeginCombo("Draw Mode", DRAW_MODE_LABELS[drawMode].c_str())) {
            for (size_t i = 0; i < DRAW_MODE_SIZE; i++) {
                const bool is_selected = (selectedDrawModeIndex == (int) i);
                if (ImGui::Selectable(DRAW_MODE_LABELS[i].c_str(), is_selected)) {
                    selectedDrawModeIndex = i;
                }

                if (is_selected) {
                    ImGui::SetItemDefaultFocus();
                }
            }
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        ImGui::HelpMarker(
            "Stretch: direct copy from source to destination\n\n"
            "Crop: Fill the target without stretching, cutting off the edges if needed\n\n"
            "Letterbox: Fit the entire image without stretching, adding black bars if needed\n\n"
            "Crop to 4:3: Crop to display as 4:3\n\n"
            "Letterbox to 4:3: Like Letterbox, but target 4:3"
            );

        if (selectedDrawModeIndex != selectedCamera->m_drawMode.load()) {
            selectedCamera->m_drawMode.store((LocalCameraDrawMode)selectedDrawModeIndex);
            selectedCamera->UpdateDrawRect();
        }

        ImGui::AlignTextToFramePadding();
        bool flipHorizontal = selectedCamera->m_flipHorizontal.load();
        if (ImGui::Checkbox("Horizontal Flip", &flipHorizontal)) {
            selectedCamera->m_flipHorizontal.store(flipHorizontal);
        }
        ImGui::SameLine();
        bool flipVertical = selectedCamera->m_flipVertical.load();
        if (ImGui::Checkbox("Vertical Flip", &flipVertical)) {
            selectedCamera->m_flipVertical.store(flipVertical);
        }
        ImGui::SameLine();
        ImGui::HelpMarker(
            "Flips are done by the CPU and can be very expensive, potentially causing frame drops! "
            "Prefer to use camera's built-in flip if available.");

        // Camera control parameters
        ImGui::Separator();
        ImGui::Text("Camera control");

        const auto &controls = selectedCamera->GetCameraControls();
        if (controls.empty()) {
            ImGui::TextDisabled("No adjustable controls reported by this camera.");
        } else {
            ImGui::Checkbox("Allow manual control", &selectedCamera->m_allowManualControl);
        }

        ImGui::BeginDisabled(!selectedCamera->m_allowManualControl || controls.empty());
        for (size_t i = 0; i < controls.size(); ++i) {
            const auto &prop = controls[i];
            const bool supportsAuto = prop.capabilities & CameraControl_Flags_Auto;
            bool automatic = supportsAuto && (prop.valueFlags & CameraControl_Flags_Auto);

            int value = prop.value;
            ImGui::BeginDisabled(automatic);
            if (ImGui::SliderInt(prop.label, &value, prop.minValue, prop.maxValue, "%d",
                    ImGuiSliderFlags_AlwaysClamp)) {
                // keyboard nudges can be smaller than one hardware step
                const auto source = ImGui::GetCurrentContext()->ActiveIdSource;
                const bool navigating = source == ImGuiInputSource_Keyboard ||
                        source == ImGuiInputSource_Gamepad;
                if (navigating && !ImGui::TempInputIsActive(ImGui::GetItemID()) &&
                        std::abs(value - prop.value) < prop.delta) {
                    value = prop.value + (value > prop.value ? prop.delta : -prop.delta);
                }
                selectedCamera->SetCameraControlProp(i, value, CameraControl_Flags_Manual);
            }
            ImGui::EndDisabled();

            if (supportsAuto) {
                ImGui::SameLine();
                ImGui::PushID(prop.label);
                if (ImGui::Checkbox("Auto", &automatic)) {
                    const auto mode = automatic
                            ? CameraControl_Flags_Auto : CameraControl_Flags_Manual;
                    selectedCamera->SetCameraControlProp(i, std::nullopt, mode);
                }
                ImGui::PopID();
            }
        }

        ImGui::Separator();

        // reset button
        if (ImGui::Button("Reset")) {
            selectedCamera->ResetCameraControlProps();
        }

        ImGui::EndDisabled();

        // save button
        ImGui::SameLine();
        if (ImGui::Button("Save")) {
            this->config_save();
        }
    }

    void CameraControl::config_save() {
        camera_config_save();
    }
}

#endif
