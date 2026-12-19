#include "setup.c"
#include <assert.h>
#include <stdio.h>

static void touch(const WCHAR *name) {
    HANDLE file = CreateFileW(name, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    assert(file != INVALID_HANDLE_VALUE);
    assert(CloseHandle(file));
}

int wmain(void) {
    module = GetModuleHandleW(NULL);
    WCHAR temp[MAX_PATH], root[MAX_PATH], launcher[MAX_PATH], hook[MAX_PATH], song[MAX_PATH];
    assert(GetTempPathW(MAX_PATH, temp));
    assert(GetTempFileNameW(temp, L"rir", 0, root));
    assert(DeleteFileW(root));
    assert(CreateDirectoryW(root, NULL));
    assert(change_installation(root, FALSE) == INVALID_FOLDER);
    assert(path_join(launcher, root, L"vodka.exe"));
    touch(launcher);
    Target target;
    assert(target_from(root, &target));
    assert(change_installation(root, FALSE) == NO_VICEHOOK);
    assert(CreateDirectoryW(target.mods, NULL));
    assert(path_join(hook, target.mods, L"ViceHook.dll"));
    touch(hook);
    assert(change_installation(root, FALSE) == OK);
    assert(change_installation(root, FALSE) == ALREADY);
    assert(path_join(song, target.music, L"آهنگ.mp3"));
    touch(song);
    assert(change_installation(root, TRUE) == OK);
    assert(change_installation(root, TRUE) == MISSING);
    assert(regular_file(song) && regular_file(hook));
    touch(target.asi);
    assert(change_installation(root, FALSE) == OTHER_VERSION);
    assert(change_installation(root, TRUE) == OTHER_VERSION);
    assert(regular_file(target.asi));
    assert(DeleteFileW(target.asi));
    WCHAR previous[MAX_PATH];
    if (GetEnvironmentVariableW(L"RADIO_TEST_OLD_ASI", previous, MAX_PATH)) {
        assert(CopyFileW(previous, target.asi, TRUE));
        assert(change_installation(root, FALSE) == OK);
        assert(change_installation(root, FALSE) == ALREADY);
        assert(change_installation(root, TRUE) == OK);
    }

    WCHAR filename[MAX_PATH], copied[MAX_PATH], renamed[MAX_PATH];
    assert(save_track(target.music, song, TRUE, L"شب تهران", filename) == TRACK_OK);
    assert(!wcscmp(filename, L"شب تهران.mp3"));
    assert(path_join(copied, target.music, filename) && regular_file(copied));
    assert(save_track(target.music, song, TRUE, L"شب تهران", filename) == TRACK_EXISTS);
    assert(save_track(target.music, copied, FALSE, L"Title - آهنگ", filename) == TRACK_OK);
    assert(path_join(renamed, target.music, filename) && regular_file(renamed));
    assert(!regular_file(copied));
    assert(save_track(target.music, song, TRUE, L"CON.txt", filename) == TRACK_BAD_NAME);
    assert(save_track(target.music, song, TRUE, L"../outside", filename) == TRACK_BAD_NAME);
    HANDLE audio = CreateFileW(song, GENERIC_WRITE, 0, NULL, TRUNCATE_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    DWORD written = 0;
    assert(audio != INVALID_HANDLE_VALUE && WriteFile(audio, "test", 4, &written, NULL) && written == 4);
    assert(CloseHandle(audio));
    assert(replace_track(target.music, renamed, song));
    WIN32_FILE_ATTRIBUTE_DATA attrs;
    assert(GetFileAttributesExW(renamed, GetFileExInfoStandard, &attrs) && attrs.nFileSizeLow == 4);
    assert(DeleteFileW(renamed) && DeleteFileW(song) && DeleteFileW(hook) && DeleteFileW(launcher));
    assert(RemoveDirectoryW(target.music) && RemoveDirectoryW(target.data));
    assert(RemoveDirectoryW(target.mods) && RemoveDirectoryW(root));
    puts("Passed: installer safety, Persian track import and rename, duplicate protection, and audio replacement.");
    return 0;
}
