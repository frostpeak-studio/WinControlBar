#pragma once
#include <string>
#include <vector>

struct CustomActionConfig {
    std::wstring id;
    std::wstring title;
    std::wstring glyph;
    std::wstring iconDarkPath;
    std::wstring iconLightPath;
    std::wstring actionType;
    std::wstring target;
    std::wstring placement;
    std::wstring folderId;
    std::wstring folderActionType;
    std::wstring folderActionTitle;
    std::wstring webhookMethod = L"POST";
    std::wstring webhookHeaders;
    std::wstring webhookBody;
    std::wstring monitorSpeed = L"medium";
    bool closeBeforeExecute = false;
    bool runAsAdmin = false;
    bool enabled = true;
};

struct HookConfig {
    bool enabled = true;
    std::wstring language;
    bool hidePager = false;
    bool rememberScrollPosition = false;
    bool hideDisabledBrightnessSliders = false;
    int maxVisibleRows = 3;
    std::wstring brightnessMode = L"off";
    std::vector<std::wstring> hiddenTileIds;
    std::vector<std::wstring> tileOrder;
    std::vector<CustomActionConfig> customActions;
};

HookConfig LoadHookConfig(const std::wstring& jsonPath);
std::string EscapeJsonUtf8(const std::wstring& w);
std::wstring Utf8ToWide(const std::string& s);
std::string WideToUtf8(const std::wstring& w);
