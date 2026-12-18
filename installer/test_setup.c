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
    assert(DeleteFileW(target.asi) && DeleteFileW(song) && DeleteFileW(hook) && DeleteFileW(launcher));
    assert(RemoveDirectoryW(target.music) && RemoveDirectoryW(target.data));
    assert(RemoveDirectoryW(target.mods) && RemoveDirectoryW(root));
    puts("Passed: folder validation, payload installation, reinstall, removal, music preservation and foreign-file protection.");
    return 0;
}

