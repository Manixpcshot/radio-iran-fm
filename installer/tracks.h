#include <commdlg.h>

#define ID_TRACKS 206
#define TRACK_DIALOG 103
#define TRACK_LIST 301
#define TRACK_TITLE 302
#define TRACK_PICK 303
#define TRACK_SAVE 304
#define TRACK_FOLDER 305
#define TRACK_REPLACE 306
#define TRACK_STATUS 307
#define TRACK_LIST_LABEL 308
#define TRACK_TITLE_LABEL 309

typedef struct {
    Target target;
    WCHAR source[MAX_PATH];
} MusicEditor;

typedef enum { TRACK_OK, TRACK_BAD_NAME, TRACK_EXISTS, TRACK_FAILED } TrackResult;

static BOOL mp3_name(const WCHAR *filename) {
    const WCHAR *ext = wcsrchr(filename, L'.');
    return ext && ext != filename && !_wcsicmp(ext, L".mp3");
}

static BOOL titled_filename(const WCHAR *title, WCHAR filename[MAX_PATH]) {
    size_t length = wcslen(title);
    if (!length || length > 120 || title[0] == L' ' ||
        title[length - 1] == L' ' || title[length - 1] == L'.' ||
        wcspbrk(title, L"<>:\"/\\|?*")) return FALSE;
    for (size_t i = 0; i < length; ++i) {
        if (title[i] < 32) return FALSE;
    }
    static const WCHAR *devices[] = {
        L"CON", L"PRN", L"AUX", L"NUL", L"CONIN$", L"CONOUT$",
        L"COM1", L"COM2", L"COM3", L"COM4", L"COM5", L"COM6", L"COM7", L"COM8", L"COM9",
        L"LPT1", L"LPT2", L"LPT3", L"LPT4", L"LPT5", L"LPT6", L"LPT7", L"LPT8", L"LPT9",
    };
    size_t prefix = wcscspn(title, L".");
    for (size_t i = 0; i < ARRAYSIZE(devices); ++i) {
        if (wcslen(devices[i]) == prefix && !_wcsnicmp(title, devices[i], prefix)) return FALSE;
    }
    return SUCCEEDED(StringCchPrintfW(filename, MAX_PATH, L"%ls.mp3", title));
}

static BOOL copy_to_staging(const WCHAR *music, const WCHAR *source, WCHAR temporary[MAX_PATH]) {
    if (!GetTempFileNameW(music, L"rir", 0, temporary)) return FALSE;
    if (CopyFileW(source, temporary, FALSE)) return TRUE;
    DWORD error = GetLastError();
    DeleteFileW(temporary);
    SetLastError(error);
    return FALSE;
}

static TrackResult save_track(const WCHAR *music, const WCHAR *original, BOOL copy,
                              const WCHAR *title, WCHAR filename[MAX_PATH]) {
    WCHAR destination[MAX_PATH];
    if (!titled_filename(title, filename) || !path_join(destination, music, filename))
        return TRACK_BAD_NAME;
    if (!copy && !wcscmp(original, destination)) return TRACK_OK;
    WCHAR temporary[MAX_PATH];
    if (copy && !copy_to_staging(music, original, temporary)) return TRACK_FAILED;
    BOOL saved = MoveFileExW(copy ? temporary : original, destination, MOVEFILE_WRITE_THROUGH);
    if (!saved) {
        DWORD error = GetLastError();
        if (copy) DeleteFileW(temporary);
        return error == ERROR_FILE_EXISTS || error == ERROR_ALREADY_EXISTS ? TRACK_EXISTS : TRACK_FAILED;
    }
    return TRACK_OK;
}

static BOOL replace_track(const WCHAR *music, const WCHAR *original, const WCHAR *source) {
    WCHAR temporary[MAX_PATH];
    if (!copy_to_staging(music, source, temporary)) return FALSE;
    BOOL changed = ReplaceFileW(original, temporary, NULL, 0, NULL, NULL);
    if (!changed) DeleteFileW(temporary);
    return changed;
}

static void display_stem(HWND dialog, const WCHAR *filename) {
    WCHAR title[MAX_PATH];
    if (FAILED(StringCchCopyW(title, ARRAYSIZE(title), filename))) return;
    WCHAR *dot = wcsrchr(title, L'.');
    if (dot) *dot = L'\0';
    SetDlgItemTextW(dialog, TRACK_TITLE, title);
}

static void editor_status(HWND dialog, const WCHAR *text) {
    SetDlgItemTextW(dialog, TRACK_STATUS, text);
}

static BOOL selection_name(HWND dialog, WCHAR filename[MAX_PATH]) {
    LRESULT index = SendDlgItemMessageW(dialog, TRACK_LIST, LB_GETCURSEL, 0, 0);
    return index != LB_ERR &&
        SendDlgItemMessageW(dialog, TRACK_LIST, LB_GETTEXT, index, (LPARAM)filename) != LB_ERR;
}

static void refresh_tracks(HWND dialog, const MusicEditor *editor, const WCHAR *select) {
    SendDlgItemMessageW(dialog, TRACK_LIST, LB_RESETCONTENT, 0, 0);
    WCHAR pattern[MAX_PATH];
    if (!path_join(pattern, editor->target.music, L"*")) return;
    WIN32_FIND_DATAW entry;
    HANDLE iterator = FindFirstFileW(pattern, &entry);
    if (iterator == INVALID_HANDLE_VALUE) return;
    do {
        if (!(entry.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) &&
            mp3_name(entry.cFileName)) {
            SendDlgItemMessageW(dialog, TRACK_LIST, LB_ADDSTRING, 0, (LPARAM)entry.cFileName);
        }
    } while (FindNextFileW(iterator, &entry));
    FindClose(iterator);
    if (select) {
        LRESULT index = SendDlgItemMessageW(dialog, TRACK_LIST, LB_FINDSTRINGEXACT, (WPARAM)-1, (LPARAM)select);
        if (index != LB_ERR) SendDlgItemMessageW(dialog, TRACK_LIST, LB_SETCURSEL, index, 0);
        display_stem(dialog, select);
    }
}

static BOOL pick_mp3(HWND dialog, WCHAR file[MAX_PATH]) {
    file[0] = L'\0';
    OPENFILENAMEW picker = {0};
    picker.lStructSize = sizeof(picker);
    picker.hwndOwner = dialog;
    picker.lpstrFilter = L"MP3 files (*.mp3)\0*.mp3\0\0";
    picker.lpstrFile = file;
    picker.nMaxFile = MAX_PATH;
    picker.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_EXPLORER;
    if (!GetOpenFileNameW(&picker)) return FALSE;
    if (!mp3_name(file)) {
        editor_status(dialog, L"یک فایل با پسوند MP3 انتخاب کن.");
        return FALSE;
    }
    return TRUE;
}

static const WCHAR *track_message(TrackResult result) {
    switch (result) {
    case TRACK_OK: return L"آهنگ ذخیره شد. بازی را دوباره اجرا کن تا فهرست به‌روز شود.";
    case TRACK_BAD_NAME: return L"نام فایل معتبر نیست. تا ۱۲۰ نویسه و بدون نشانه‌های غیرمجاز ویندوز وارد کن.";
    case TRACK_EXISTS: return L"آهنگی با این نام وجود دارد. نام دیگری وارد کن یا فایل قبلی را جایگزین کن.";
    default: return L"ذخیره انجام نشد. دسترسی فایل را بررسی کن و اگر بازی باز است، آن را ببند.";
    }
}

static INT_PTR CALLBACK track_dialog(HWND dialog, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_INITDIALOG) {
        MusicEditor *editor = (MusicEditor *)lparam;
        SetWindowLongPtrW(dialog, DWLP_USER, (LONG_PTR)editor);
        SetWindowTextW(dialog, L"آهنگ‌های Radio Iran FM");
        SetDlgItemTextW(dialog, TRACK_LIST_LABEL, L"آهنگ‌های پوشهٔ اصلی");
        SetDlgItemTextW(dialog, TRACK_TITLE_LABEL, L"نام نمایشی آهنگ");
        SetDlgItemTextW(dialog, TRACK_PICK, L"افزودن MP3");
        SetDlgItemTextW(dialog, TRACK_SAVE, L"ذخیرهٔ نام");
        SetDlgItemTextW(dialog, TRACK_REPLACE, L"جایگزینی فایل");
        SetDlgItemTextW(dialog, TRACK_FOLDER, L"باز کردن پوشه");
        SetDlgItemTextW(dialog, IDCANCEL, L"بستن");
        editor_status(dialog, L"آهنگی را انتخاب کن یا یک فایل MP3 اضافه کن.");
        SendDlgItemMessageW(dialog, TRACK_TITLE, EM_SETLIMITTEXT, 120, 0);
        refresh_tracks(dialog, editor, NULL);
        return TRUE;
    }
    if (message != WM_COMMAND) return FALSE;
    MusicEditor *editor = (MusicEditor *)GetWindowLongPtrW(dialog, DWLP_USER);
    if (!editor) return FALSE;
    WCHAR filename[MAX_PATH], file[MAX_PATH];
    switch (LOWORD(wparam)) {
    case IDCANCEL:
        EndDialog(dialog, 0);
        return TRUE;
    case TRACK_LIST:
        if (HIWORD(wparam) == LBN_SELCHANGE && selection_name(dialog, filename)) {
            editor->source[0] = L'\0';
            display_stem(dialog, filename);
            editor_status(dialog, L"نام آهنگ را ویرایش کن و «ذخیرهٔ نام» را بزن.");
        }
        return TRUE;
    case TRACK_PICK:
        if (pick_mp3(dialog, file)) {
            StringCchCopyW(editor->source, MAX_PATH, file);
            SendDlgItemMessageW(dialog, TRACK_LIST, LB_SETCURSEL, (WPARAM)-1, 0);
            const WCHAR *leaf = wcsrchr(file, L'\\');
            display_stem(dialog, leaf ? leaf + 1 : file);
            editor_status(dialog, L"نام دلخواه را بنویس و «ذخیرهٔ نام» را بزن تا آهنگ به پوشهٔ مود کپی شود.");
            SetFocus(GetDlgItem(dialog, TRACK_TITLE));
        }
        return TRUE;
    case TRACK_SAVE: {
        BOOL copy = !!editor->source[0];
        if (copy)
            StringCchCopyW(file, MAX_PATH, editor->source);
        else if (!selection_name(dialog, filename) || !path_join(file, editor->target.music, filename)) {
            editor_status(dialog, L"برای وارد کردن فایل جدید «افزودن MP3» را بزن یا یک آهنگ از فهرست انتخاب کن.");
            return TRUE;
        }
        WCHAR title[MAX_PATH];
        GetDlgItemTextW(dialog, TRACK_TITLE, title, ARRAYSIZE(title));
        TrackResult result = save_track(editor->target.music, file, copy, title, filename);
        if (result == TRACK_OK) {
            editor->source[0] = L'\0';
            refresh_tracks(dialog, editor, filename);
        }
        editor_status(dialog, track_message(result));
        return TRUE;
    }
    case TRACK_REPLACE: {
        WCHAR original[MAX_PATH];
        if (!selection_name(dialog, filename) || !path_join(original, editor->target.music, filename)) {
            editor_status(dialog, L"یک آهنگ از فهرست انتخاب کن.");
            return TRUE;
        }
        if (!pick_mp3(dialog, file)) return TRUE;
        if (MessageBoxW(dialog, L"فایل صوتی قبلی جایگزین می‌شود و نام آهنگ حفظ می‌شود. ادامه بدهم؟",
                        L"جایگزینی MP3", MB_YESNO | MB_DEFBUTTON2 | MB_ICONQUESTION | MB_RIGHT | MB_RTLREADING) != IDYES)
            return TRUE;
        editor_status(dialog, replace_track(editor->target.music, original, file)
            ? L"فایل صوتی جایگزین شد. نام آهنگ حفظ شد."
            : L"جایگزینی انجام نشد. دسترسی فایل را بررسی کن.");
        return TRUE;
    }
    case TRACK_FOLDER:
        ShellExecuteW(dialog, L"open", editor->target.music, NULL, NULL, SW_SHOWNORMAL);
        return TRUE;
    }
    return FALSE;
}

static void manage_tracks(HWND window) {
    WCHAR folder[MAX_PATH];
    GetWindowTextW(folder_edit, folder, ARRAYSIZE(folder));
    MusicEditor editor = {0};
    if (!target_from(folder, &editor.target)) {
        MessageBoxW(window, result_text(INVALID_FOLDER, FALSE), L"پوشهٔ آهنگ‌ها",
                    MB_OK | MB_ICONINFORMATION | MB_RIGHT | MB_RTLREADING);
        return;
    }
    if (!ensure_directory(editor.target.mods) || !ensure_directory(editor.target.data) ||
        !ensure_directory(editor.target.music)) {
        MessageBoxW(window, result_text(file_error(GetLastError()), FALSE), L"پوشهٔ آهنگ‌ها",
                    MB_OK | MB_ICONERROR | MB_RIGHT | MB_RTLREADING);
        return;
    }
    DialogBoxParamW(module, MAKEINTRESOURCEW(TRACK_DIALOG), window, track_dialog, (LPARAM)&editor);
}
