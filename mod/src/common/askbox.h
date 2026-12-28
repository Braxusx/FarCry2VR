// askbox.h - a Windows question box with named buttons (TaskDialog from common controls 6), used by the mod before the game
// opens (FC2VRCheck.exe) and by the launcher. Falls back to a plain message box where TaskDialog isn't available.
// Shared with Sleeping Dogs VR and Dragon's Dogma VR.
#pragma once
#include <windows.h>
#include <commctrl.h>
#include <string>
#include <vector>

namespace askbox {
struct Button { int id; std::wstring text; };
struct Extra {
    const wchar_t* checkText = nullptr; bool* checked = nullptr;   // a "don't show this again" box
    bool (*closeWhen)() = nullptr;                                 // asked a few times a second: true closes the box (returns 0)
    bool info = false;                                             // information icon instead of the warning one
    bool quiet = false;                                            // on top, but the game keeps the focus (a fullscreen game would minimize)
};
// Keeps a new box from taking the focus. A click on it activates it as usual once it is on screen.
inline bool& HoldFocus() { static bool hold = false; return hold; }
inline LRESULT CALLBACK NoFocus(int code, WPARAM w, LPARAM l) { return code == HCBT_ACTIVATE && HoldFocus() ? 1 : CallNextHookEx(nullptr, code, w, l); }
struct Call { bool topmost, quiet; bool (*closeWhen)(); bool closed; };
inline HRESULT CALLBACK Front(HWND h, UINT msg, WPARAM, LPARAM, LONG_PTR data) {
    Call* c = (Call*)data;
    if (msg == TDN_CREATED && c->topmost) { SetWindowPos(h, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | (c->quiet ? SWP_NOACTIVATE : 0)); if (!c->quiet) SetForegroundWindow(h); }
    if (msg == TDN_TIMER) HoldFocus() = false;
    if (msg == TDN_TIMER && c->closeWhen && !c->closed && c->closeWhen()) { c->closed = true; PostMessageW(h, TDM_CLICK_BUTTON, IDCANCEL, 0); }
    return S_OK;
}
// Returns the id of the chosen button; closing the box gives cancelId; 0 = closeWhen closed it. manifestModule: a module with a
// common controls 6 manifest as resource 24/2 (for a dll inside a program that has none), or null when the program has one.
inline int Ask(HWND owner, HMODULE manifestModule, const wchar_t* title, const std::wstring& headline, const std::wstring& text,
               const std::vector<Button>& buttons, int defaultId, int cancelId, const Extra& x = Extra()) {
    ULONG_PTR cookie = 0; HANDLE ctx = INVALID_HANDLE_VALUE;
    if (manifestModule) {
        wchar_t p[MAX_PATH]; GetModuleFileNameW(manifestModule, p, MAX_PATH);
        ACTCTXW a = { sizeof a }; a.dwFlags = ACTCTX_FLAG_RESOURCE_NAME_VALID | ACTCTX_FLAG_HMODULE_VALID; a.lpSource = p; a.hModule = manifestModule; a.lpResourceName = MAKEINTRESOURCEW(2);
        ctx = CreateActCtxW(&a); if (ctx != INVALID_HANDLE_VALUE) ActivateActCtx(ctx, &cookie);
    }
    typedef HRESULT(WINAPI * TDI)(const TASKDIALOGCONFIG*, int*, int*, BOOL*);
    HMODULE cc = LoadLibraryW(L"comctl32.dll"); TDI td = cc ? (TDI)(void*)GetProcAddress(cc, "TaskDialogIndirect") : nullptr;
    int got = 0; bool shown = false; Call call = { owner == nullptr, x.quiet, x.closeWhen, false };
    if (x.checked) *x.checked = false;
    if (td) {
        std::vector<TASKDIALOG_BUTTON> b; for (const auto& i : buttons) b.push_back({ i.id, i.text.c_str() });
        TASKDIALOGCONFIG c = {}; c.cbSize = sizeof c; c.hwndParent = owner; c.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_POSITION_RELATIVE_TO_WINDOW;
        if (x.closeWhen || x.quiet) c.dwFlags |= TDF_CALLBACK_TIMER;
        c.pszWindowTitle = title; c.pszMainIcon = x.info ? TD_INFORMATION_ICON : TD_WARNING_ICON; c.pszMainInstruction = headline.c_str(); c.pszContent = text.c_str();
        c.cxWidth = 270;
        c.cButtons = (UINT)b.size(); c.pButtons = b.data(); c.nDefaultButton = defaultId; c.pfCallback = Front; c.lpCallbackData = (LONG_PTR)&call;
        if (x.checkText) c.pszVerificationText = x.checkText;
        HHOOK hook = nullptr; if (x.quiet) { HoldFocus() = true; hook = SetWindowsHookExW(WH_CBT, NoFocus, nullptr, GetCurrentThreadId()); }
        BOOL v = FALSE; shown = SUCCEEDED(td(&c, &got, nullptr, &v)) && got != 0; if (x.checked) *x.checked = shown && v;
        if (hook) UnhookWindowsHookEx(hook); HoldFocus() = false;
    }
    if (cookie) DeactivateActCtx(0, cookie);
    if (ctx != INVALID_HANDLE_VALUE) ReleaseActCtx(ctx);
    if (call.closed) return 0;
    if (!shown) {   // Yes / No / Cancel stand for the buttons in order
        static const wchar_t* k[] = { L"Yes", L"No", L"Cancel" }; static const int ids[] = { IDYES, IDNO, IDCANCEL };
        std::wstring t = headline + L"\n\n" + text + L"\n\n"; for (size_t i = 0; i < buttons.size() && i < 3; ++i) t += std::wstring(k[i]) + L" = " + buttons[i].text + L"\n";
        int m = MessageBoxW(owner, t.c_str(), title, (buttons.size() > 2 ? MB_YESNOCANCEL : MB_YESNO) | (x.info ? MB_ICONINFORMATION : MB_ICONWARNING) | (owner ? 0 : MB_TOPMOST | MB_SETFOREGROUND));
        got = cancelId; for (size_t i = 0; i < buttons.size() && i < 3; ++i) if (ids[i] == m) got = buttons[i].id;
    }
    for (const auto& i : buttons) if (i.id == got) return got;
    return cancelId;
}
} // namespace askbox
