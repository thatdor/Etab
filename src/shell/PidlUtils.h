#pragma once

#include <windows.h>
#include <shlobj.h>
#include <wil/resource.h>

#include <type_traits>
#include <string>
#include <string_view>

namespace etab {

using UniquePidl = wil::unique_cotaskmem_ptr<std::remove_pointer_t<PIDLIST_ABSOLUTE>>;

UniquePidl ClonePidl(PCIDLIST_ABSOLUTE pidl);
UniquePidl ParsePathToPidl(std::wstring_view path);
UniquePidl GetKnownFolderPidl(REFKNOWNFOLDERID rfid);

std::wstring GetDisplayNameFromPidl(PCIDLIST_ABSOLUTE pidl, SIGDN sigdn = SIGDN_NORMALDISPLAY);
std::wstring GetEditablePathFromPidl(PCIDLIST_ABSOLUTE pidl);

wil::unique_hicon GetSmallIconFromPidl(PCIDLIST_ABSOLUTE pidl);

}  // namespace etab
