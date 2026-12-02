// SPDX-License-Identifier: BSD-3-Clause
// Atomic replace of a just-written save file on Windows. A virus scanner or the search indexer may hold the new
// file (or the old one) open for a moment after it is written; MoveFileExW then fails with "Access is denied" or a
// sharing violation and the save was lost with an error box (seen 2026-12-02 on a game exit). Those errors are
// retried for up to 2 s; any other error, or one that lasts, is returned as before (GetLastError kept).
#pragma once
#ifdef _WIN32
#include <windows.h>

namespace gdl {
inline BOOL move_file_retrying(const wchar_t* from, const wchar_t* to, DWORD flags) {
    for (int attempt = 0;; ++attempt) {
        if (MoveFileExW(from, to, flags)) return TRUE;
        const DWORD error = GetLastError();
        const bool transient = error == ERROR_ACCESS_DENIED || error == ERROR_SHARING_VIOLATION || error == ERROR_LOCK_VIOLATION;
        if (!transient || attempt >= 40) { SetLastError(error); return FALSE; }
        Sleep(50);
    }
}
}  // namespace gdl
#endif
