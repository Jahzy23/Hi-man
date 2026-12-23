#include "Tool.h"

#include <cstdio>
#include <fstream>
#include <sstream>

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <imgui.h>

#include "config/OffsetsFile.h"
#include "core/Log.h"
#include "core/ModuleScan.h"
#include "render/PresentHook.h"

namespace ron {
namespace {

std::wstring DirectoryOf(void* module) {
    wchar_t path[MAX_PATH] = {};
    const DWORD length = GetModuleFileNameW(static_cast<HMODULE>(module), path, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) return L".\\";
    std::wstring full(path, length);
    const std::size_t slash = full.find_last_of(L"\\/");
    return (slash == std::wstring::npos) ? L".\\" : full.substr(0, slash + 1);
}

bool ReadWholeFile(const std::wstring& path, std::string& out) {
    std::ifstream file(path.c_str(), std::ios::binary);
    if (!file) return false;
    std::ostringstream buffer;
    buffer << file.rdbuf();
    out = buffer.str();
    return true;
}

bool WriteWholeFile(const std::wstring& path, const std::string& text) {
    std::ofstream file(path.c_str(), std::ios::binary);
    if (!file) return false;
    file << text;
    return file.good();
}

}  // namespace

Tool& Tool::Instance() {
    static Tool instance;
    return instance;
}

bool Tool::Startup(void* selfModule, std::string* outError) {
    const std::wstring directory = DirectoryOf(selfModule);
    logPath_ = directory + L"ron_tool.log";
    configPath_ = directory + L"offsets.ini";
    core::LogInit(logPath_);
    RON_LOG_INFO("Tool: starting up");

    std::string moduleError;
    if (!core::QueryMainModule(module_, &moduleError)) {
        if (outError) *outError = "could not read the game module: " + moduleError;
        Shutdown();
        return false;
    }
    RON_LOG_INFO("Tool: module '%s' base=0x%llX size=0x%llX", module_.name.c_str(),
                 static_cast<unsigned long long>(module_.base),
                 static_cast<unsigned long long>(module_.imageSize));

    ReloadOffsets();

    render::PresentCallbacks callbacks;
    callbacks.onPresent = [this](IDXGISwapChain* swapChain) { OnPresent(swapChain); };
    callbacks.onResizeBegin = [this]() { OnResizeBegin(); };
    callbacks.onResizeEnd = [this](IDXGISwapChain* swapChain) { OnResizeEnd(swapChain); };

    std::string hookError;
    if (!render::InstallPresentHook(std::move(callbacks), &hookError)) {
        if (outError) *outError = "could not install the present hook: " + hookError;
        Shutdown();
        return false;
    }

    render::SetActiveOverlay(&overlay_);
    RON_LOG_INFO("Tool: startup complete");
    return true;
}

void Tool::Shutdown() {
    RON_LOG_INFO("Tool: shutting down");
    aim_.enabled = false;
    esp_.enabled = false;
    aimApplier_.Release();

    // Stop the detours calling back into us before tearing the overlay down.
    render::RemovePresentHook();
    render::SetActiveOverlay(nullptr);
    overlay_.Shutdown();
    core::LogShutdown();
}

void Tool::ReloadOffsets() {
    offsets_ = config::OffsetTable{};
    names_.ClearCache();
    gWorldAddress_ = 0;
    namePoolAddress_ = 0;
    globalsError_.clear();

    std::string text;
    if (!ReadWholeFile(configPath_, text)) {
        loadResult_ = config::LoadResult{};
        loadResult_.errors.push_back("offsets.ini was not found next to the DLL");
        // Drop a template beside the DLL so there is something to fill in.
        if (WriteWholeFile(configPath_ + L".template", config::GenerateTemplateIni())) {
            loadResult_.errors.push_back("a template was written to offsets.ini.template");
        }
        RON_LOG_WARN("Tool: no offsets.ini next to the DLL -- nothing can be armed.");
        return;
    }

    config::LoadOffsetsIni(text, offsets_, loadResult_);
    RON_LOG_INFO("Tool: loaded %zu offsets from offsets.ini (%zu errors, %zu warnings)",
                 loadResult_.loadedCount, loadResult_.errors.size(), loadResult_.warnings.size());
    for (const std::string& error : loadResult_.errors) RON_LOG_ERROR("  offsets.ini: %s", error.c_str());
    for (const std::string& warning : loadResult_.warnings) RON_LOG_WARN("  offsets.ini: %s", warning.c_str());

    identity_ = core::CheckIdentity(module_, loadResult_.moduleName, loadResult_.expectedImageSize);
    if (!identity_.Proven()) {
        RON_LOG_WARN("Tool: module identity NOT proven: %s", identity_.detail.c_str());
    } else {
        RON_LOG_INFO("Tool: module identity matches the config (build '%s')", loadResult_.buildTag.c_str());
    }

    RON_LOG_INFO("Tool: offset table:\n%s", offsets_.Describe().c_str());

    std::string globalsError;
    if (!ResolveGlobals(&globalsError)) {
        globalsError_ = globalsError;
        RON_LOG_WARN("Tool: globals not resolved: %s", globalsError.c_str());
    }
}

bool Tool::ResolveGlobals(std::string* outError) {
    gWorldAddress_ = 0;
    namePoolAddress_ = 0;

    if (!offsets_.IsSet(config::Key::GWorld)) {
        if (outError) *outError = "GWorld is unset";
        return false;
    }
    if (!module_.RvaToVa(offsets_.Raw(config::Key::GWorld), gWorldAddress_)) {
        if (outError) *outError = "the GWorld RVA does not land inside the module";
        gWorldAddress_ = 0;
        return false;
    }

    if (offsets_.IsSet(config::Key::FNamePool)) {
        if (module_.RvaToVa(offsets_.Raw(config::Key::FNamePool), namePoolAddress_)) {
            std::string nameError;
            if (!names_.Initialise(offsets_, namePoolAddress_, &nameError)) {
                RON_LOG_WARN("Tool: name resolution unavailable: %s", nameError.c_str());
                namePoolAddress_ = 0;
            }
        } else {
            RON_LOG_WARN("Tool: the FNamePool RVA does not land inside the module");
            namePoolAddress_ = 0;
        }
    }
    return true;
}

void Tool::OnResizeBegin() { overlay_.ReleaseTargets(); }

void Tool::OnResizeEnd(IDXGISwapChain* swapChain) { overlay_.RebuildTargets(swapChain); }

void Tool::OnPresent(IDXGISwapChain* swapChain) {
    if (overlayFailed_) return;
    if (!overlay_.IsReady()) {
        std::string error;
        if (!overlay_.Initialise(swapChain, &error)) {
            // A failure here is structural -- the wrong graphics API, or no
            // backbuffer -- so retrying every frame would just create and
            // destroy a device forever. Fail once, loudly, and stop.
            overlayFailed_ = true;
            overlayError_ = error;
            RON_LOG_ERROR("Overlay: %s", error.c_str());
            return;
        }
    }

    overlay_.BeginFrame();

    const bool armed = offsets_.Ready(config::kFeatureEsp) && gWorldAddress_ != 0 &&
                       (identity_.Proven() || overrideIdentity_);

    if (armed && (esp_.enabled || aim_.enabled)) {
        const math::Viewport viewport{overlay_.Width(), overlay_.Height()};
        if (sdk::BuildSnapshot(offsets_, module_, gWorldAddress_, names_, snapshotSettings_, viewport,
                               snapshot_)) {
            if (esp_.enabled) {
                overlay_.DrawEsp(features::BuildDrawList(snapshot_, esp_), colours_);
            }
            if (aim_.enabled) {
                lastDecision_ = features::ComputeAim(snapshot_, aim_, snapshot_.view.rotation,
                                                     lastAimActor_, ImGui::GetIO().DeltaTime);
                lastAimActor_ = lastDecision_.actor;
                aimApplier_.Configure(VK_XBUTTON2, overlay_.Window());
                aimApplier_.Apply(lastDecision_, aim_, offsets_, snapshot_.playerController);
            } else {
                aimApplier_.Release();
                lastAimActor_ = 0;
            }
        } else {
            // A snapshot that fails is normal in menus and between missions.
            lastAimActor_ = 0;
            aimApplier_.Release();
        }
    } else {
        aimApplier_.Release();
    }

    if (overlay_.MenuVisible()) DrawMenu();

    overlay_.EndFrame();
}

void Tool::DrawMenu() {
    ImGui::SetNextWindowSize(ImVec2(460, 540), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Ready or Not tool  [Insert]")) {
        ImGui::End();
        return;
    }

    // --- status -----------------------------------------------------------
    const bool offsetsReady = offsets_.Ready(config::kFeatureEsp);
    const bool identityOk = identity_.Proven();

    ImGui::TextUnformatted("Module");
    ImGui::Separator();
    ImGui::Text("%s  base 0x%llX  size 0x%llX", module_.name.c_str(),
                static_cast<unsigned long long>(module_.base),
                static_cast<unsigned long long>(module_.imageSize));
    if (identityOk) {
        ImGui::TextColored(ImVec4(0.3f, 0.9f, 0.3f, 1.0f), "Identity matches config build '%s'",
                           loadResult_.buildTag.c_str());
    } else {
        ImGui::TextColored(ImVec4(1.0f, 0.5f, 0.2f, 1.0f), "Identity NOT proven");
        ImGui::TextWrapped("%s", identity_.detail.c_str());
        ImGui::Checkbox("Use the offsets anyway (they were measured on another build)",
                        &overrideIdentity_);
    }

    ImGui::Spacing();
    ImGui::TextUnformatted("Offsets");
    ImGui::Separator();
    ImGui::Text("%zu loaded, %zu errors", loadResult_.loadedCount, loadResult_.errors.size());
    if (!offsetsReady) {
        ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.4f, 1.0f), "ESP is blocked. Missing:");
        for (const config::Descriptor* descriptor : offsets_.MissingFor(config::kFeatureEsp)) {
            ImGui::BulletText("%s", descriptor->name);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s\n\nFind it: %s", descriptor->purpose,
                                                          descriptor->recipe);
        }
    }
    if (!globalsError_.empty()) {
        ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.4f, 1.0f), "%s", globalsError_.c_str());
    }
    if (!names_.IsReady()) {
        ImGui::TextColored(ImVec4(1.0f, 0.8f, 0.3f, 1.0f),
                           "Name resolution is off: actors cannot be classified, so the class "
                           "filter does nothing.");
    }
    if (ImGui::Button("Reload offsets.ini")) ReloadOffsets();

    // --- features -----------------------------------------------------------
    ImGui::Spacing();
    if (ImGui::CollapsingHeader("ESP", ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::BeginDisabled(!offsetsReady || (!identityOk && !overrideIdentity_));
        ImGui::Checkbox("Enabled", &esp_.enabled);
        ImGui::Checkbox("Box", &esp_.drawBox);
        ImGui::Checkbox("Health bar", &esp_.drawHealthBar);
        ImGui::SameLine();
        if (!offsets_.Ready(config::kFeatureHealth)) {
            ImGui::TextColored(ImVec4(1.0f, 0.8f, 0.3f, 1.0f), "(health offsets unset)");
        }
        ImGui::Checkbox("Name", &esp_.drawName);
        ImGui::Checkbox("Distance", &esp_.drawDistance);
        ImGui::SliderFloat("Box aspect", &esp_.boxAspect, 0.2f, 1.0f, "%.2f");
        ImGui::SliderFloat("Min box height (px)", &esp_.minBoxHeightPixels, 1.0f, 40.0f, "%.0f");
        ImGui::SliderFloat("Max distance (m)", &esp_.maxDistanceMetres, 0.0f, 500.0f, "%.0f");
        int snapline = static_cast<int>(esp_.snapline);
        if (ImGui::Combo("Snapline", &snapline, "Off\0Bottom\0Top\0Centre\0")) {
            esp_.snapline = static_cast<features::SnaplineOrigin>(snapline);
        }
        ImGui::EndDisabled();
    }

    if (ImGui::CollapsingHeader("Aim", ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::BeginDisabled(!offsetsReady || (!identityOk && !overrideIdentity_));
        ImGui::Checkbox("Enabled (hold Mouse5)", &aim_.enabled);

        int gate = static_cast<int>(aim_.gate);
        if (ImGui::Combo("Gate", &gate, "Angular cone (deg)\0Screen radius (px)\0")) {
            aim_.gate = static_cast<features::AimGate>(gate);
        }
        if (aim_.gate == features::AimGate::AngularCone) {
            ImGui::SliderFloat("Cone (deg)", &aim_.coneDegrees, 0.5f, 60.0f, "%.1f");
        } else {
            ImGui::SliderFloat("Radius (px)", &aim_.radiusPixels, 5.0f, 600.0f, "%.0f");
        }

        int point = static_cast<int>(aim_.point);
        if (ImGui::Combo("Aim at", &point, "Root (feet)\0Upper body (fallback height)\0")) {
            aim_.point = static_cast<features::AimPoint>(point);
        }
        ImGui::TextColored(ImVec4(1.0f, 0.8f, 0.3f, 1.0f),
                           "Upper body uses a stated %.0f-unit offset, not a measured bone.",
                           snapshotSettings_.fallbackAimHeight);
        ImGui::SliderFloat("Aim height (units)", &snapshotSettings_.fallbackAimHeight, 0.0f, 250.0f,
                           "%.0f");

        ImGui::SliderFloat("Smoothing (divisor)", &aim_.smoothing, 1.0f, 30.0f, "%.1f");
        ImGui::SliderFloat("Max step (deg/frame)", &aim_.maxStepDegrees, 0.0f, 90.0f, "%.1f");
        ImGui::SliderFloat("Min distance (m)", &aim_.minDistanceMetres, 0.0f, 100.0f, "%.0f");
        ImGui::SliderFloat("Max distance (m)", &aim_.maxDistanceMetres, 0.0f, 500.0f, "%.0f");
        ImGui::Checkbox("Sticky target", &aim_.stickyTarget);
        ImGui::Checkbox("Only targets with health > 0", &aim_.requireVisibleHealth);

        int output = static_cast<int>(aim_.output);
        if (ImGui::Combo("Output", &output, "Mouse delta\0Write ControlRotation\0")) {
            aim_.output = static_cast<features::AimOutput>(output);
        }
        if (aim_.output == features::AimOutput::MouseDelta) {
            ImGui::SliderFloat("deg per mouse count", &aim_.degreesPerCount, 0.0f, 0.5f, "%.4f");
            if (!(aim_.degreesPerCount > 0.0f)) {
                ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.4f, 1.0f),
                                   "UNCALIBRATED: no input will be sent until this is measured.");
            }
        } else if (!offsets_.IsSet(config::Key::APlayerController_ControlRotation)) {
            ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.4f, 1.0f),
                               "APlayerController_ControlRotation is unset; this mode cannot run.");
        }
        ImGui::EndDisabled();
    }

    if (ImGui::CollapsingHeader("Class filter")) {
        ImGui::TextWrapped(
            "With no filter every actor in the level is listed, which is how the pawn class names "
            "are found in the first place. Add a substring once the names are known.");
        ImGui::InputText("##filter", filterInput_, sizeof(filterInput_));
        ImGui::SameLine();
        if (ImGui::Button("Add") && filterInput_[0] != '\0') {
            snapshotSettings_.classFilters.emplace_back(filterInput_);
            filterInput_[0] = '\0';
        }
        for (std::size_t i = 0; i < snapshotSettings_.classFilters.size();) {
            ImGui::PushID(static_cast<int>(i));
            ImGui::BulletText("%s", snapshotSettings_.classFilters[i].c_str());
            ImGui::SameLine();
            const bool remove = ImGui::SmallButton("x");
            ImGui::PopID();
            if (remove) {
                snapshotSettings_.classFilters.erase(snapshotSettings_.classFilters.begin() +
                                                     static_cast<std::ptrdiff_t>(i));
            } else {
                ++i;
            }
        }
        ImGui::Checkbox("Keep actors whose class could not be read",
                        &snapshotSettings_.keepUnclassified);
    }

    if (ImGui::CollapsingHeader("Frame")) {
        if (snapshot_.valid) {
            ImGui::Text("world 0x%llX  local pawn 0x%llX",
                        static_cast<unsigned long long>(snapshot_.world),
                        static_cast<unsigned long long>(snapshot_.localPawn));
            ImGui::Text("camera %.0f %.0f %.0f  pitch %.1f yaw %.1f  fov %.1f",
                        static_cast<double>(snapshot_.view.location.x),
                        static_cast<double>(snapshot_.view.location.y),
                        static_cast<double>(snapshot_.view.location.z),
                        static_cast<double>(snapshot_.view.rotation.pitch),
                        static_cast<double>(snapshot_.view.rotation.yaw),
                        static_cast<double>(snapshot_.view.fovDegrees));
            ImGui::Text("actors: %d seen, %d rejected, %d filtered, %zu kept", snapshot_.actorsSeen,
                        snapshot_.actorsRejected, snapshot_.actorsFiltered, snapshot_.entities.size());
            if (lastDecision_.hasTarget) {
                ImGui::Text("aim target 0x%llX  gate %.1f",
                            static_cast<unsigned long long>(lastDecision_.actor),
                            static_cast<double>(lastDecision_.gateMetric));
            }
        } else {
            ImGui::TextWrapped("No snapshot: %s", snapshot_.failureReason.empty()
                                                      ? "features are off"
                                                      : snapshot_.failureReason.c_str());
        }
        ImGui::Text("viewport %dx%d", overlay_.Width(), overlay_.Height());
        if (ImGui::TreeNode("Actor list (first 40)")) {
            int shown = 0;
            for (const sdk::Entity& entity : snapshot_.entities) {
                if (shown++ >= 40) break;
                ImGui::Text("0x%llX  %-28s %6.1fm", static_cast<unsigned long long>(entity.actor),
                            entity.className.empty() ? "(class unknown)" : entity.className.c_str(),
                            static_cast<double>(entity.distanceMetres));
            }
            ImGui::TreePop();
        }
    }

    ImGui::Spacing();
    ImGui::Separator();
    if (ImGui::Button("Unload")) wantsUnload_ = true;
    ImGui::SameLine();
    ImGui::TextDisabled("log: ron_tool.log");

    ImGui::End();
}

}  // namespace ron
