#pragma once

#include <windows.h>

namespace etab {

class IAcceleratorHost {
public:
    virtual ~IAcceleratorHost() = default;
    virtual HWND GetMainHwnd() const = 0;
    virtual HWND GetAddressEditHwnd() const = 0;
    virtual HWND GetQuickSearchHwnd() const = 0;
    virtual HWND GetQuickSearchEditHwnd() const = 0;
    virtual HWND GetCommandPaletteHwnd() const { return nullptr; }
    virtual HWND GetCommandPaletteEditHwnd() const { return nullptr; }
    virtual bool HandleAddressEditKey(const MSG& msg) = 0;
    virtual bool HandleQuickSearchKey(const MSG& msg) = 0;
    virtual bool HandleCommandPaletteKey(const MSG& msg) {
        (void)msg;
        return false;
    }
    virtual bool HandleAppShortcut(const MSG& msg) = 0;
    virtual bool TryBeginQuickSearchFromKey(MSG& msg) = 0;
    virtual bool TranslateActiveViewAccelerator(MSG& msg) = 0;
};

class AcceleratorRouter {
public:
    static bool ProcessMessage(IAcceleratorHost& host, MSG& msg);
};

}  // namespace etab
