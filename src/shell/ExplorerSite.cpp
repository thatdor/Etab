#include "shell/ExplorerSite.h"

#include <shlguid.h>

namespace etab {

ExplorerSite::ExplorerSite(IExplorerSiteHost* host) noexcept : m_host(host) {}

void ExplorerSite::Detach() noexcept {
    m_host = nullptr;
}

IFACEMETHODIMP ExplorerSite::QueryInterface(REFIID riid, void** ppv) noexcept {
    if (!ppv) {
        return E_POINTER;
    }
    *ppv = nullptr;

    if (riid == IID_IUnknown || riid == IID_IServiceProvider) {
        *ppv = static_cast<IServiceProvider*>(this);
    } else if (riid == IID_IExplorerPaneVisibility) {
        *ppv = static_cast<IExplorerPaneVisibility*>(this);
    } else if (riid == IID_IExplorerBrowserEvents) {
        *ppv = static_cast<IExplorerBrowserEvents*>(this);
    } else {
        return E_NOINTERFACE;
    }

    AddRef();
    return S_OK;
}

IFACEMETHODIMP_(ULONG) ExplorerSite::AddRef() noexcept {
    return m_refCount.fetch_add(1, std::memory_order_relaxed) + 1;
}

IFACEMETHODIMP_(ULONG) ExplorerSite::Release() noexcept {
    const ULONG count = m_refCount.fetch_sub(1, std::memory_order_acq_rel) - 1;
    if (count == 0) {
        delete this;
    }
    return count;
}

IFACEMETHODIMP ExplorerSite::QueryService(REFGUID guidService, REFIID riid, void** ppv) noexcept {
    if (!ppv) {
        return E_POINTER;
    }
    *ppv = nullptr;

    if (guidService == SID_ExplorerPaneVisibility) {
        return QueryInterface(riid, ppv);
    }
    return E_NOINTERFACE;
}

IFACEMETHODIMP ExplorerSite::GetPaneState(REFEXPLORERPANE ep, EXPLORERPANESTATE* peps) noexcept {
    if (!peps) {
        return E_POINTER;
    }

    m_paneQueryCount.fetch_add(1, std::memory_order_relaxed);

    if (IsEqualGUID(ep, EP_NavPane)) {
        m_navPaneAllowedCount.fetch_add(1, std::memory_order_relaxed);
        *peps = EPS_DEFAULT_ON | EPS_INITIALSTATE;
        return S_OK;
    }

    if (IsEqualGUID(ep, EP_StatusBar)) {
        const bool show = m_host ? m_host->IsStatusBarVisible() : true;
        *peps = (show ? EPS_DEFAULT_ON : EPS_DEFAULT_OFF) | EPS_FORCE;
        return S_OK;
    }

    if (IsEqualGUID(ep, EP_Commands) ||
        IsEqualGUID(ep, EP_Commands_Organize) ||
        IsEqualGUID(ep, EP_Commands_View) ||
        IsEqualGUID(ep, EP_Ribbon) ||
        IsEqualGUID(ep, EP_QueryPane) ||
        IsEqualGUID(ep, EP_DetailsPane) ||
        IsEqualGUID(ep, EP_PreviewPane)) {
        if (IsEqualGUID(ep, EP_Ribbon) || IsEqualGUID(ep, EP_Commands)) {
            m_ribbonBlockedCount.fetch_add(1, std::memory_order_relaxed);
        }
        *peps = EPS_DEFAULT_OFF | EPS_FORCE;
        return S_OK;
    }

    *peps = EPS_DONTCARE;
    return S_OK;
}

IFACEMETHODIMP ExplorerSite::OnNavigationPending(PCIDLIST_ABSOLUTE pidlFolder) noexcept {
    if (m_host) {
        try {
            m_host->OnNavigationPending(pidlFolder);
        } catch (...) {
        }
    }
    return S_OK;
}

IFACEMETHODIMP ExplorerSite::OnViewCreated(IShellView* psv) noexcept {
    if (m_host) {
        try {
            m_host->OnViewCreated(psv);
        } catch (...) {
        }
    }
    return S_OK;
}

IFACEMETHODIMP ExplorerSite::OnNavigationComplete(PCIDLIST_ABSOLUTE pidlFolder) noexcept {
    if (m_host) {
        try {
            m_host->OnNavigationComplete(pidlFolder);
        } catch (...) {
        }
    }
    return S_OK;
}

IFACEMETHODIMP ExplorerSite::OnNavigationFailed(PCIDLIST_ABSOLUTE pidlFolder) noexcept {
    if (m_host) {
        try {
            m_host->OnNavigationFailed(pidlFolder);
        } catch (...) {
        }
    }
    return S_OK;
}

}  // namespace etab
