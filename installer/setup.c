#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <wincrypt.h>
#include <shlobj.h>
#include <shellapi.h>
#include <strsafe.h>
#include <string.h>
#include <wchar.h>

#define WIDTH 760
#define HEIGHT 505
#define ASI_RESOURCE 101
#define BACKDROP_RESOURCE 102
#define ID_FOLDER 201
#define ID_BROWSE 202
#define ID_INSTALL 203
#define ID_REMOVE 204
#define ID_GUIDE 205
#ifndef RADIO_DISPLAY_VERSION
#define RADIO_DISPLAY_VERSION L"0.2.0"
#endif

static HINSTANCE module;
static HWND folder_edit;
static HFONT body_font, button_font, title_font, subtitle_font;
static HBITMAP backdrop;
static const WCHAR asi_name[] = L"RadioIranFM.asi";
static const WCHAR *status = L"پوشه‌ای را انتخاب کن که فایل vodka.exe داخل آن است.";

typedef struct {
    WCHAR mods[MAX_PATH];
    WCHAR data[MAX_PATH];
    WCHAR music[MAX_PATH];
    WCHAR asi[MAX_PATH];
} Target;

typedef enum {
    OK, ALREADY, MISSING, OTHER_VERSION, INVALID_FOLDER, NO_VICEHOOK,
    IN_USE, NO_ACCESS, WRITE_FAILED, RESOURCE_FAILED
} Result;

static BOOL path_join(WCHAR out[MAX_PATH], const WCHAR *base, const WCHAR *name) {
    size_t length = wcslen(base);
    if (!length) return FALSE;
    return SUCCEEDED(StringCchPrintfW(out, MAX_PATH, L"%ls%ls%ls", base,
        base[length - 1] == L'\\' ? L"" : L"\\", name));
}

static BOOL regular_file(const WCHAR *path) {
    DWORD attrs = GetFileAttributesW(path);
    return attrs != INVALID_FILE_ATTRIBUTES && !(attrs & FILE_ATTRIBUTE_DIRECTORY);
}

static BOOL target_from(const WCHAR *input, Target *target) {
    WCHAR root[MAX_PATH], launcher[MAX_PATH];
    DWORD length = GetFullPathNameW(input, MAX_PATH, root, NULL);
    return *input && length && length < MAX_PATH &&
        path_join(launcher, root, L"vodka.exe") && regular_file(launcher) &&
        path_join(target->mods, root, L"mods") &&
        path_join(target->data, target->mods, L"RadioIranFM") &&
        path_join(target->music, target->data, L"music") &&
        path_join(target->asi, target->mods, asi_name);
}

static BOOL ensure_directory(const WCHAR *path) {
    if (CreateDirectoryW(path, NULL)) return TRUE;
    DWORD attrs = GetFileAttributesW(path);
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY);
}

static Result file_error(DWORD error) {
    if (error == ERROR_SHARING_VIOLATION || error == ERROR_LOCK_VIOLATION) return IN_USE;
    if (error == ERROR_ACCESS_DENIED) return NO_ACCESS;
    return WRITE_FAILED;
}

static const BYTE *payload(DWORD *bytes) {
    HRSRC resource = FindResourceW(module, MAKEINTRESOURCEW(ASI_RESOURCE), RT_RCDATA);
    if (!resource) return NULL;
    *bytes = SizeofResource(module, resource);
    HGLOBAL data = LoadResource(module, resource);
    return data && *bytes ? LockResource(data) : NULL;
}

static Result compare_payload(HANDLE file, const BYTE *data, DWORD size) {
    LARGE_INTEGER actual;
    if (!GetFileSizeEx(file, &actual)) return file_error(GetLastError());
    if (actual.QuadPart != size) return OTHER_VERSION;
    BYTE buffer[8192];
    while (size > 0) {
        DWORD chunk = size < sizeof(buffer) ? size : (DWORD)sizeof(buffer);
        DWORD read;
        if (!ReadFile(file, buffer, chunk, &read, NULL)) return file_error(GetLastError());
        if (read != chunk || memcmp(buffer, data, chunk)) return OTHER_VERSION;
        data += chunk;
        size -= chunk;
    }
    return OK;
}

static Result inspect_existing(const WCHAR *path, const BYTE *data, DWORD size, BOOL remove) {
    DWORD access = GENERIC_READ | (remove ? DELETE : 0);
    HANDLE file = CreateFileW(path, access, FILE_SHARE_READ, NULL, OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (file == INVALID_HANDLE_VALUE) {
        DWORD error = GetLastError();
        return (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) ? MISSING : file_error(error);
    }
    BY_HANDLE_FILE_INFORMATION info;
    Result result = GetFileInformationByHandle(file, &info) &&
        !(info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)
        ? compare_payload(file, data, size) : OTHER_VERSION;
    if (result == OK && remove) {
        FILE_DISPOSITION_INFO disposition = {TRUE};
        if (!SetFileInformationByHandle(file, FileDispositionInfo, &disposition, sizeof(disposition)))
            result = file_error(GetLastError());
    }
    CloseHandle(file);
    return result;
}

static HANDLE open_previous_release(const WCHAR *path) {
    // Both binaries for 0.1.0: the GitHub release and the original local build.
    static const BYTE published[32] = {0x1D,0x1E,0x90,0x9A,0xB9,0xD2,0xF3,0x10,0xCD,0x3B,0x56,0xEF,0x36,0x7C,0xF8,0xFD,0xBE,0x03,0xEA,0xBD,0x61,0xFF,0x36,0x1F,0xF0,0xAF,0xC7,0x6F,0x28,0x04,0x4B,0x67};
    static const BYTE local[32] = {0x28,0x35,0x93,0x99,0x1B,0x8C,0xB2,0xA4,0xD5,0x21,0x5B,0x51,0xF5,0x4D,0x1F,0x81,0xC2,0x46,0xFB,0xA8,0x9E,0x4C,0xFA,0x68,0xF1,0xAE,0x24,0x09,0xD4,0x95,0x05,0x23};
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE,
        NULL, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (file == INVALID_HANDLE_VALUE) return file;
    BY_HANDLE_FILE_INFORMATION info;
    if (GetFileInformationByHandle(file, &info) &&
        !(info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) && !info.nFileSizeHigh &&
        (info.nFileSizeLow == 299520 || info.nFileSizeLow == 1964374)) {
        BYTE *bytes = HeapAlloc(GetProcessHeap(), 0, info.nFileSizeLow);
        if (bytes) {
            BYTE digest[32];
            DWORD read, length = sizeof(digest);
            BOOL known = ReadFile(file, bytes, info.nFileSizeLow, &read, NULL) &&
                read == info.nFileSizeLow &&
                CryptHashCertificate2(L"SHA256", 0, NULL, bytes, read, digest, &length) &&
                length == sizeof(digest) &&
                (!memcmp(digest, published, length) || !memcmp(digest, local, length));
            HeapFree(GetProcessHeap(), 0, bytes);
            if (known) return file;
        }
    }
    CloseHandle(file);
    return INVALID_HANDLE_VALUE;
}

static Result install(const Target *target, const BYTE *data, DWORD size) {
    WCHAR hook[MAX_PATH];
    if (!path_join(hook, target->mods, L"ViceHook.dll") || !regular_file(hook)) return NO_VICEHOOK;
    Result existing = inspect_existing(target->asi, data, size, FALSE);
    if (existing != MISSING && existing != OK && existing != OTHER_VERSION) return existing;
    if (existing == OTHER_VERSION) {
        HANDLE previous = open_previous_release(target->asi);
        if (previous == INVALID_HANDLE_VALUE) return OTHER_VERSION;
        CloseHandle(previous);
    }
    if (!ensure_directory(target->data) || !ensure_directory(target->music))
        return file_error(GetLastError());
    if (existing == OK) return ALREADY;

    WCHAR temporary[MAX_PATH];
    if (!GetTempFileNameW(target->mods, L"rir", 0, temporary)) return file_error(GetLastError());
    HANDLE file = CreateFileW(temporary, GENERIC_WRITE, 0, NULL, TRUNCATE_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    Result result = WRITE_FAILED;
    if (file != INVALID_HANDLE_VALUE) {
        DWORD written = 0;
        if (!WriteFile(file, data, size, &written, NULL))
            result = file_error(GetLastError());
        else if (written == size)
            result = FlushFileBuffers(file) ? OK : file_error(GetLastError());
        CloseHandle(file);
    } else {
        result = file_error(GetLastError());
    }
    if (result == OK) {
        HANDLE previous = existing == OTHER_VERSION ? open_previous_release(target->asi) : INVALID_HANDLE_VALUE;
        if (existing == OTHER_VERSION && previous == INVALID_HANDLE_VALUE) {
            result = OTHER_VERSION;
        } else if (previous != INVALID_HANDLE_VALUE) {
            CloseHandle(previous);
            if (!ReplaceFileW(target->asi, temporary, NULL, 0, NULL, NULL))
                result = file_error(GetLastError());
        } else if (!MoveFileExW(temporary, target->asi, MOVEFILE_WRITE_THROUGH)) {
            DWORD error = GetLastError();
            result = (error == ERROR_ALREADY_EXISTS || error == ERROR_FILE_EXISTS)
                ? OTHER_VERSION : file_error(error);
        }
    }
    if (result != OK) DeleteFileW(temporary);
    return result;
}

static Result change_installation(const WCHAR *folder, BOOL remove) {
    Target target;
    if (!target_from(folder, &target)) return INVALID_FOLDER;
    DWORD size;
    const BYTE *data = payload(&size);
    if (!data) return RESOURCE_FAILED;
    return remove ? inspect_existing(target.asi, data, size, TRUE) : install(&target, data, size);
}

static const WCHAR *result_text(Result result, BOOL remove) {
    switch (result) {
    case OK: return remove ? L"مود حذف شد. پوشهٔ موسیقی و آهنگ‌ها در جای خود هستند."
                           : L"رادیو نصب شد. آهنگ‌ها را در mods\\RadioIranFM\\music بریز.";
    case ALREADY: return L"این نسخه از رادیو قبلاً نصب شده است.";
    case MISSING: return L"فایل مود در پوشهٔ انتخاب‌شده پیدا نشد.";
    case OTHER_VERSION: return L"نسخهٔ فایل موجود شناخته نشد. برای حذف آن از نصب‌کنندهٔ همان نسخه استفاده کن.";
    case INVALID_FOLDER: return L"پوشه‌ای را انتخاب کن که فایل vodka.exe داخل آن است.";
    case NO_VICEHOOK: return L"ViceHook.dll پیدا نشد. ابتدا Vice City Trainer را در همین پوشه نصب کن.";
    case IN_USE: return L"فایل در حال استفاده است. VODKA را ببند و دوباره امتحان کن.";
    case NO_ACCESS: return L"ویندوز اجازهٔ تغییر این پوشه یا فایل را نداد.";
    case RESOURCE_FAILED: return L"فایل مود در بستهٔ نصب پیدا نشد.";
    default: return L"عملیات کامل نشد. دسترسی نوشتن و فضای دیسک را بررسی کن.";
    }
}

#include "tracks.h"

static void choose_folder(HWND window) {
    BROWSEINFOW picker = {0};
    picker.hwndOwner = window;
    picker.lpszTitle = L"پوشهٔ حاوی vodka.exe را انتخاب کن";
    picker.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE | BIF_NONEWFOLDERBUTTON;
    PIDLIST_ABSOLUTE selection = SHBrowseForFolderW(&picker);
    if (!selection) return;
    WCHAR path[MAX_PATH];
    if (SHGetPathFromIDListW(selection, path)) SetWindowTextW(folder_edit, path);
    CoTaskMemFree(selection);
}

static void guide(HWND window) {
    MessageBoxW(window,
        L"۱. VODKA را ببند و پوشه‌ای را انتخاب کن که vodka.exe و ترینر در آن نصب شده‌اند.\n\n"
        L"۲. «نصب مود» را بزن. برای افزودن و نام‌گذاری MP3 از «آهنگ‌ها» استفاده کن یا فایل‌ها را در پوشهٔ زیر بریز.\n"
        L"\x200e mods\\RadioIranFM\\music \x200e\n\n"
        L"۳. بازی را باز کن. در Story Mode سوار ماشین شو و از چرخ رادیو Radio Iran FM را انتخاب کن. نام آهنگ کنار صفحه نشان داده می‌شود.\n\n"
        L"برای به‌روزرسانی فهرست آهنگ‌ها بازی را دوباره اجرا کن. دکمهٔ «حذف مود» فقط پلاگین رادیو را حذف می‌کند.",
        L"راهنمای Radio Iran FM", MB_OK | MB_ICONINFORMATION | MB_RIGHT | MB_RTLREADING);
}

static void paint_text(HDC dc, HFONT font, COLORREF color, RECT bounds, const WCHAR *text, UINT flags) {
    HFONT previous = SelectObject(dc, font);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, color);
    DrawTextW(dc, text, -1, &bounds, flags | DT_NOPREFIX);
    SelectObject(dc, previous);
}

static void filled(HDC dc, const RECT *rect, COLORREF color) {
    HBRUSH brush = CreateSolidBrush(color);
    FillRect(dc, rect, brush);
    DeleteObject(brush);
}

static void paint_window(HWND window) {
    PAINTSTRUCT paint;
    HDC dc = BeginPaint(window, &paint);
    RECT body = {0, 0, WIDTH, HEIGHT}, line = {0, 276, WIDTH, 278};
    filled(dc, &body, RGB(18, 19, 34));
    if (backdrop) {
        HDC art = CreateCompatibleDC(dc);
        HGDIOBJ old = SelectObject(art, backdrop);
        SetStretchBltMode(dc, HALFTONE);
        StretchBlt(dc, 0, 0, WIDTH, 276, art, 0, 0, 1140, 414, SRCCOPY);
        SelectObject(art, old);
        DeleteDC(art);
    }
    filled(dc, &line, RGB(228, 87, 130));
    RECT title = {34, 85, 440, 153}, subtitle = {36, 152, 540, 184};
    paint_text(dc, title_font, RGB(255, 242, 249), title, L"Radio Iran FM", DT_LEFT | DT_SINGLELINE);
    paint_text(dc, subtitle_font, RGB(252, 166, 202), subtitle, L"GTA VI  /  VODKA  /  " RADIO_DISPLAY_VERSION, DT_LEFT | DT_SINGLELINE);
    RECT label = {30, 294, 730, 318}, details = {30, 443, 730, 492};
    paint_text(dc, body_font, RGB(239, 237, 247), label, L"پوشهٔ نصب VODKA", DT_RIGHT | DT_RTLREADING);
    paint_text(dc, body_font, RGB(198, 202, 222), details, status, DT_RIGHT | DT_RTLREADING | DT_WORDBREAK);
    EndPaint(window, &paint);
}

static void draw_button(const DRAWITEMSTRUCT *item) {
    BOOL main = item->CtlID == ID_INSTALL;
    BOOL pressed = (item->itemState & ODS_SELECTED) != 0;
    COLORREF background = main ? (pressed ? RGB(201, 111, 158) : RGB(249, 159, 200))
                               : (pressed ? RGB(68, 61, 93) : RGB(43, 40, 66));
    filled(item->hDC, &item->rcItem, background);
    WCHAR text[64];
    GetWindowTextW(item->hwndItem, text, ARRAYSIZE(text));
    paint_text(item->hDC, button_font, main ? RGB(28, 17, 40) : RGB(244, 239, 248),
        item->rcItem, text, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_RTLREADING);
    if (item->itemState & ODS_FOCUS) {
        RECT border = item->rcItem;
        InflateRect(&border, -4, -4);
        DrawFocusRect(item->hDC, &border);
    }
}

static void button(HWND parent, int id, const WCHAR *label, int x, int y, int width, int height) {
    CreateWindowW(L"BUTTON", label, WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
        x, y, width, height, parent, (HMENU)(INT_PTR)id, module, NULL);
}

static LRESULT CALLBACK window_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    switch (message) {
    case WM_CREATE:
        folder_edit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
            156, 320, 574, 34, window, (HMENU)ID_FOLDER, module, NULL);
        SendMessageW(folder_edit, WM_SETFONT, (WPARAM)body_font, TRUE);
        SendMessageW(folder_edit, EM_SETLIMITTEXT, MAX_PATH - 1, 0);
        button(window, ID_BROWSE, L"انتخاب پوشه", 30, 320, 114, 34);
        button(window, ID_INSTALL, L"نصب مود", 567, 372, 163, 50);
        button(window, ID_TRACKS, L"آهنگ‌ها", 388, 372, 163, 50);
        button(window, ID_REMOVE, L"حذف مود", 209, 372, 163, 50);
        button(window, ID_GUIDE, L"راهنما", 30, 372, 163, 50);
        return 0;
    case WM_DRAWITEM:
        draw_button((const DRAWITEMSTRUCT *)lparam);
        return TRUE;
    case WM_COMMAND:
        if (HIWORD(wparam) != BN_CLICKED) break;
        switch (LOWORD(wparam)) {
        case ID_BROWSE: choose_folder(window); return 0;
        case ID_GUIDE: guide(window); return 0;
        case ID_TRACKS: manage_tracks(window); return 0;
        case ID_INSTALL:
        case ID_REMOVE: {
            WCHAR folder[MAX_PATH];
            GetWindowTextW(folder_edit, folder, ARRAYSIZE(folder));
            BOOL remove = LOWORD(wparam) == ID_REMOVE;
            status = result_text(change_installation(folder, remove), remove);
            RECT details = {0, 432, WIDTH, HEIGHT};
            InvalidateRect(window, &details, FALSE);
            return 0;
        }
        }
        break;
    case WM_PAINT: paint_window(window); return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(window, message, wparam, lparam);
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE previous, PWSTR command, int show) {
    (void)previous;
    (void)command;
    module = instance;
    HRESULT com = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    body_font = CreateFontW(-18, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    button_font = CreateFontW(-19, 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    title_font = CreateFontW(-52, 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    subtitle_font = CreateFontW(-19, 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    backdrop = LoadBitmapW(module, MAKEINTRESOURCEW(BACKDROP_RESOURCE));
    WNDCLASSW cls = {0};
    cls.lpfnWndProc = window_proc;
    cls.hInstance = instance;
    cls.hCursor = LoadCursorW(NULL, IDC_ARROW);
    cls.lpszClassName = L"RadioIranFMSetup";
    const DWORD style = WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    RECT size = {0, 0, WIDTH, HEIGHT};
    AdjustWindowRect(&size, style, FALSE);
    HWND window = RegisterClassW(&cls) ? CreateWindowW(cls.lpszClassName, L"Radio Iran FM – نصب و حذف مود",
        style, CW_USEDEFAULT, CW_USEDEFAULT, size.right - size.left, size.bottom - size.top,
        NULL, NULL, instance, NULL) : NULL;
    int result = 1;
    if (window) {
        ShowWindow(window, show);
        MSG msg;
        BOOL next;
        while ((next = GetMessageW(&msg, NULL, 0, 0)) > 0) {
            if (!IsDialogMessageW(window, &msg)) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
        }
        result = next == 0 ? 0 : 1;
    }
    DeleteObject(body_font);
    DeleteObject(button_font);
    DeleteObject(title_font);
    DeleteObject(subtitle_font);
    if (backdrop) DeleteObject(backdrop);
    if (SUCCEEDED(com)) CoUninitialize();
    return result;
}
