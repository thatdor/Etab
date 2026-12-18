#pragma once

#include <windows.h>
#include <shlobj.h>
#include <shobjidl.h>

#include <atomic>
#include <cstdint>

namespace etab {

struct PaneVisibilityConfig {
    bool statusBar = true;
    bool navPane = true;
    bool previewPane = false;
    bool detailsPane = false;
};

class IExplorerSiteHost {
public:
    virtual ~IExplorerSiteHost() = default;
    virtual bool OnNavigationPending(PCIDLIST_ABSOLUTE pidl) = 0;
    virtual void OnViewCreated(IShellView* view) = 0;
    virtual void OnNavigationComplete(PCIDLIST_ABSOLUTE pidl) = 0;
    virtual void OnNavigationFailed(PCIDLIST_ABSOLUTE pidl) = 0;
    virtual bool IsStatusBarVisible() const = 0;
    virtual bool IsNavPaneVisible() const { return true; }
    virtual bool IsPreviewPaneVisible() const { return false; }
    virtual bool IsDetailsPaneVisible() const { return false; }
};

class ExplorerSite final : public IServiceProvider,
                           public IExplorerPaneVisibility,
                           public IExplorerBrowserEvents {
public:
    explicit ExplorerSite(IExplorerSiteHost* host) noexcept;

    void Detach() noexcept;

    // Diagnostic counters for verification.
    uint32_t PaneVisibilityQueryCount() const noexcept {
        return m_paneQueryCount.load(std::memory_order_relaxed);
    }
    uint32_t NavPaneAllowedCount() const noexcept {
        return m_navPaneAllowedCount.load(std::memory_order_relaxed);
    }
    uint32_t RibbonBlockedCount() const noexcept {
        return m_ribbonBlockedCount.load(std::memory_order_relaxed);
    }

    // IUnknown
    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) noexcept override;
    IFACEMETHODIMP_(ULONG) AddRef() noexcept override;
    IFACEMETHODIMP_(ULONG) Release() noexcept override;

    // IServiceProvider
    IFACEMETHODIMP QueryService(REFGUID guidService, REFIID riid, void** ppv) noexcept override;

    // IExplorerPaneVisibility
    IFACEMETHODIMP GetPaneState(REFEXPLORERPANE ep, EXPLORERPANESTATE* peps) noexcept override;

    // IExplorerBrowserEvents
    IFACEMETHODIMP OnNavigationPending(PCIDLIST_ABSOLUTE pidlFolder) noexcept override;
    IFACEMETHODIMP OnViewCreated(IShellView* psv) noexcept override;
    IFACEMETHODIMP OnNavigationComplete(PCIDLIST_ABSOLUTE pidlFolder) noexcept override;
    IFACEMETHODIMP OnNavigationFailed(PCIDLIST_ABSOLUTE pidlFolder) noexcept override;

private:
    ~ExplorerSite() = default;

    std::atomic<ULONG> m_refCount{1};
    IExplorerSiteHost* m_host = nullptr;

    std::atomic<uint32_t> m_paneQueryCount{0};
    std::atomic<uint32_t> m_navPaneAllowedCount{0};
    std::atomic<uint32_t> m_ribbonBlockedCount{0};
};

}  // namespace etab
