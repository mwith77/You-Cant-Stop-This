#include <windows.h>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>

#undef near
#undef far

#define TLOU_PLUGIN
#include "tlou_plugin_sdk.h"

#ifdef _MSC_VER
#define CANT_STOP_TRY    __try
#define CANT_STOP_EXCEPT __except (EXCEPTION_EXECUTE_HANDLER)
#else
#define CANT_STOP_TRY    if (1)
#define CANT_STOP_EXCEPT else
#endif

static const char* const modBaseName = "you_cant_stop_this";


static char global_logPath[MAX_PATH];
static char global_iniPath[MAX_PATH];

#define CANT_STOP_LOG_MOST_BYTES (1024u * 1024u)
#define CANT_STOP_LOG_LINE_MOST  4096

static SRWLOCK global_logLock = SRWLOCK_INIT;

static void writeLog(const char* fmt, ...) {
    if (!global_logPath[0]) return;
    char line[CANT_STOP_LOG_LINE_MOST];
    SYSTEMTIME now;
    GetLocalTime(&now);
    int used = sprintf_s(line, "%04u-%02u-%02u %02u:%02u:%02u.%03u  ",
                         now.wYear, now.wMonth, now.wDay, now.wHour,
                         now.wMinute, now.wSecond, now.wMilliseconds);
    if (used < 0) return;
    va_list ap;
    va_start(ap, fmt);
    const int text = _vsnprintf_s(line + used, sizeof(line) - used - 1,
                                  _TRUNCATE, fmt, ap);
    va_end(ap);
    used = text < 0 ? (int)strlen(line) : used + text;
    line[used++] = '\n';

    AcquireSRWLockExclusive(&global_logLock);
    char* out = (char*)malloc(CANT_STOP_LOG_MOST_BYTES);
    if (out) {
        memcpy(out, line, (size_t)used);
        size_t total = (size_t)used;
        const HANDLE old = CreateFileA(global_logPath, GENERIC_READ,
                                       FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                       FILE_ATTRIBUTE_NORMAL, nullptr);
        if (old != INVALID_HANDLE_VALUE) {
            DWORD got = 0;
            const DWORD room = (DWORD)(CANT_STOP_LOG_MOST_BYTES - total);
            if (ReadFile(old, out + total, room, &got, nullptr)) {
                LARGE_INTEGER size;
                if (GetFileSizeEx(old, &size) && size.QuadPart > (LONGLONG)got)
                    while (got > 0 && out[total + got - 1] != '\n') --got;
                total += got;
            }
            CloseHandle(old);
        }
        char fresh[MAX_PATH];
        if (sprintf_s(fresh, "%s.new", global_logPath) > 0) {
            const HANDLE file = CreateFileA(fresh, GENERIC_WRITE, 0, nullptr,
                                            CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL,
                                            nullptr);
            if (file != INVALID_HANDLE_VALUE) {
                DWORD wrote = 0;
                const BOOL ok = WriteFile(file, out, (DWORD)total, &wrote, nullptr)
                             && wrote == (DWORD)total;
                CloseHandle(file);
                if (ok) MoveFileExA(fresh, global_logPath, MOVEFILE_REPLACE_EXISTING);
                else DeleteFileA(fresh);
            }
        }
        free(out);
    }
    ReleaseSRWLockExclusive(&global_logLock);
}

static int formatInto(char* out, size_t room, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    const int written = _vsnprintf_s(out, room, _TRUNCATE, fmt, ap);
    va_end(ap);
    if (written >= 0) return 1;
    out[0] = 0;
    return 0;
}

static void writeStampDate(char* out, size_t room, uint32_t stamp) {
    const __time64_t seconds = stamp;
    struct tm when;
    if (_gmtime64_s(&when, &seconds) != 0) {
        formatInto(out, room, "an unknown date");
        return;
    }
    formatInto(out, room, "%04d-%02d-%02d %02d:%02d:%02d UTC",
               when.tm_year + 1900, when.tm_mon + 1, when.tm_mday,
               when.tm_hour, when.tm_min, when.tm_sec);
}



extern "C" IMAGE_DOS_HEADER __ImageBase;

static const char utf8ByteOrderMark[] = "\xEF\xBB\xBF";

static const char missingSettingMark[] = "\x01missing\x01";

static const char* defaultSettingsText(HMODULE module, DWORD* length) {
    *length = 0;
    const HRSRC found = FindResourceA(module, "DEFAULT_SETTINGS",
                                      (LPCSTR)RT_RCDATA);
    const HGLOBAL loaded = found ? LoadResource(module, found) : nullptr;
    const char* text = loaded ? (const char*)LockResource(loaded) : nullptr;
    if (!text) return nullptr;
    DWORD size = SizeofResource(module, found);
    if (size >= 3 && memcmp(text, utf8ByteOrderMark, 3) == 0) {
        text += 3;
        size -= 3;
    }
    if (!size) return nullptr;
    *length = size;
    return text;
}

static int settingIsPresent(const char* path, const char* section,
                            const char* key) {
    char held[sizeof(missingSettingMark) + 1];
    SetLastError(0);
    GetPrivateProfileStringA(section, key, missingSettingMark, held,
                             (DWORD)sizeof(held), path);
    const DWORD error = GetLastError();
    if (strcmp(held, missingSettingMark) != 0) return 1;
    if (error == ERROR_FILE_NOT_FOUND) return 0;
    SetLastError(error);
    return -1;
}

struct DefaultSetting {
    char section[256];
    char key[256];
    char value[512];
};

static int copyTrimmed(char* out, size_t room, const char* first,
                       const char* last) {
    while (first < last && (*first == ' ' || *first == '\t')) ++first;
    while (last > first && (last[-1] == ' ' || last[-1] == '\t')) --last;
    out[0] = 0;
    if ((size_t)(last - first) >= room) return 0;
    memcpy(out, first, (size_t)(last - first));
    out[last - first] = 0;
    return 1;
}

static int nextDefaultSetting(const char** at, const char* end,
                              DefaultSetting* setting) {
    while (*at < end) {
        const char* first = *at;
        const char* last = first;
        while (last < end && *last != '\r' && *last != '\n') ++last;
        *at = last;
        while (*at < end && (**at == '\r' || **at == '\n')) ++*at;

        while (first < last && (*first == ' ' || *first == '\t')) ++first;
        if (first == last || *first == ';') continue;
        if (*first == '[') {
            const char* close = (const char*)memchr(first, ']',
                                                    (size_t)(last - first));
            if (!close
                || !copyTrimmed(setting->section, sizeof(setting->section),
                                first + 1, close))
                setting->section[0] = 0;
            continue;
        }
        const char* equals = (const char*)memchr(first, '=',
                                                 (size_t)(last - first));
        if (!setting->section[0] || !equals
            || !copyTrimmed(setting->key, sizeof(setting->key), first, equals)
            || !setting->key[0]
            || !copyTrimmed(setting->value, sizeof(setting->value), equals + 1,
                            last))
            continue;
        return 1;
    }
    return 0;
}

static void addMissingSettings(const char* path, const char* text,
                               DWORD length) {
    const char* at = text;
    DefaultSetting setting = {};
    while (nextDefaultSetting(&at, text + length, &setting)) {
        const int present = settingIsPresent(path, setting.section,
                                             setting.key);
        if (present > 0) continue;
        if (present < 0) {
            const DWORD error = GetLastError();
            writeLog("SETTINGS %s could not be read (Windows error %lu), so "
                     "[%s] %s and the settings after it were not looked up, "
                     "and those it lacks take their default values", path,
                     error, setting.section, setting.key);
            return;
        }
        if (!WritePrivateProfileStringA(setting.section, setting.key,
                                        setting.value, path)) {
            const DWORD error = GetLastError();
            writeLog("SETTINGS [%s] %s could not be added to %s (Windows error "
                     "%lu), so it and the settings after it that the file "
                     "lacks take their default values", setting.section,
                     setting.key, path, error);
            return;
        }
    }
}

static void writeDefaultSettings(HMODULE module, const char* path) {
    if (!path || !path[0]) return;
    DWORD length = 0;
    const char* const text = defaultSettingsText(module, &length);
    if (!text) {
        writeLog("SETTINGS the default settings are not built into this DLL, "
                 "so none were written to %s", path);
        return;
    }

    int empty = 0;
    const HANDLE file = CreateFileA(path, GENERIC_READ,
                                    FILE_SHARE_READ | FILE_SHARE_WRITE
                                        | FILE_SHARE_DELETE,
                                    nullptr, OPEN_EXISTING,
                                    FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        const DWORD error = GetLastError();
        if (error != ERROR_FILE_NOT_FOUND) {
            writeLog("SETTINGS %s could not be read (Windows error %lu), so "
                     "no settings were added to it, and those it lacks take "
                     "their default values", path, error);
            return;
        }
    } else {
        OVERLAPPED whole = {};
        LARGE_INTEGER size = {};
        char first[3] = {};
        DWORD got = 0;
        const BOOL locked = LockFileEx(file, 0, 0, MAXDWORD, MAXDWORD, &whole);
        const BOOL looked = locked && GetFileSizeEx(file, &size)
                            && ReadFile(file, first, (DWORD)sizeof(first),
                                        &got, nullptr);
        const DWORD error = looked ? ERROR_SUCCESS : GetLastError();
        if (locked) UnlockFileEx(file, 0, MAXDWORD, MAXDWORD, &whole);
        CloseHandle(file);
        if (!looked) {
            writeLog("SETTINGS %s could not be read (Windows error %lu), so "
                     "no settings were added to it, and those it lacks take "
                     "their default values", path, error);
            return;
        }
        if (size.QuadPart > 0) {
            if (got == sizeof(first)
                && memcmp(first, utf8ByteOrderMark, sizeof(first)) == 0)
                writeLog("SETTINGS %s starts with a UTF-8 byte-order mark, "
                         "which Windows reads as part of its first line, so no "
                         "settings were added to it", path);
            else
                addMissingSettings(path, text, length);
            return;
        }
        empty = 1;
    }

    char newPath[MAX_PATH];
    if (_snprintf_s(newPath, sizeof(newPath), _TRUNCATE, "%s.new", path) < 0) {
        writeLog("SETTINGS %s is too long a path to write the default "
                 "settings beside it", path);
        return;
    }
    const HANDLE out = CreateFileA(newPath, GENERIC_WRITE, 0, nullptr,
                                   CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL,
                                   nullptr);
    if (out == INVALID_HANDLE_VALUE) {
        const DWORD error = GetLastError();
        writeLog("SETTINGS %s could not be made (Windows error %lu), so the "
                 "default settings were not written to %s", newPath, error,
                 path);
        return;
    }
    DWORD written = 0;
    DWORD error = ERROR_SUCCESS;
    if (!WriteFile(out, text, length, &written, nullptr)) error = GetLastError();
    else if (written != length) error = ERROR_WRITE_FAULT;
    else if (!FlushFileBuffers(out)) error = GetLastError();
    if (!CloseHandle(out) && error == ERROR_SUCCESS) error = GetLastError();

    if (error == ERROR_SUCCESS) {
        DWORD kept = ERROR_SUCCESS;
        if (empty) {
            const HANDLE old = CreateFileA(path, DELETE | FILE_READ_ATTRIBUTES,
                                           0, nullptr, OPEN_EXISTING,
                                           FILE_ATTRIBUTE_NORMAL, nullptr);
            if (old == INVALID_HANDLE_VALUE) {
                if (GetLastError() != ERROR_FILE_NOT_FOUND) kept = GetLastError();
            } else {
                LARGE_INTEGER size = {};
                FILE_DISPOSITION_INFO gone = { TRUE };
                if (GetFileSizeEx(old, &size) && size.QuadPart == 0
                    && !SetFileInformationByHandle(old, FileDispositionInfo,
                                                   &gone, (DWORD)sizeof(gone)))
                    kept = GetLastError();
                CloseHandle(old);
            }
        }
        if (kept != ERROR_SUCCESS) {
            DeleteFileA(newPath);
            writeLog("SETTINGS %s is empty and could not be replaced (Windows "
                     "error %lu), so the default settings were not written to "
                     "it, and the settings take their default values", path,
                     kept);
            return;
        }
        if (MoveFileExA(newPath, path, 0)) return;
        error = GetLastError();
    }
    DeleteFileA(newPath);
    if (error == ERROR_ALREADY_EXISTS || error == ERROR_FILE_EXISTS) {
        addMissingSettings(path, text, length);
        return;
    }
    writeLog("SETTINGS the default settings could not be written to %s "
             "(Windows error %lu), so the settings take their default values",
             path, error);
}


#define CANT_STOP_SMALLEST_POINTER 0x10000ull
#define CANT_STOP_LARGEST_POINTER  0x00007FFFFFFFFFFFull

static int readQword(uint64_t address, uint64_t* out) {
    if (address < CANT_STOP_SMALLEST_POINTER || address > CANT_STOP_LARGEST_POINTER) return 0;
    int ok = 0;
    CANT_STOP_TRY { *out = *(const uint64_t*)address; ok = 1; }
    CANT_STOP_EXCEPT { ok = 0; }
    return ok;
}

static int readDword(uint64_t address, unsigned int* out) {
    if (address < CANT_STOP_SMALLEST_POINTER || address > CANT_STOP_LARGEST_POINTER) return 0;
    int ok = 0;
    CANT_STOP_TRY { *out = *(const unsigned int*)address; ok = 1; }
    CANT_STOP_EXCEPT { ok = 0; }
    return ok;
}

static int readByte(uint64_t address, unsigned char* out) {
    if (address < CANT_STOP_SMALLEST_POINTER || address > CANT_STOP_LARGEST_POINTER) return 0;
    int ok = 0;
    CANT_STOP_TRY { *out = *(const unsigned char*)address; ok = 1; }
    CANT_STOP_EXCEPT { ok = 0; }
    return ok;
}

static int writeByte(uint64_t address, unsigned char value) {
    if (address < CANT_STOP_SMALLEST_POINTER || address > CANT_STOP_LARGEST_POINTER) return 0;
    int ok = 0;
    CANT_STOP_TRY { *(unsigned char*)address = value; ok = 1; }
    CANT_STOP_EXCEPT { ok = 0; }
    return ok;
}

static uint64_t global_moduleBase = 0;
static uint64_t global_moduleSize = 0;
static uint64_t global_textBase = 0;
static uint64_t global_textSize = 0;

static int inCode(uint64_t address) {
    return address >= global_textBase
        && address < global_textBase + global_textSize;
}

static int inData(uint64_t address) {
    return address >= global_moduleBase
        && address < global_moduleBase + global_moduleSize && !inCode(address);
}

static int readMemory(uint64_t address, void* out, size_t length) {
    if (address < CANT_STOP_SMALLEST_POINTER || address > CANT_STOP_LARGEST_POINTER)
        return 0;
    int ok = 0;
    CANT_STOP_TRY { memcpy(out, (const void*)address, length); ok = 1; }
    CANT_STOP_EXCEPT { ok = 0; }
    return ok;
}

static int global_originalBytesFromLoader = 0;

static int readGameBytes(uint64_t address, void* out, size_t length) {
    if (address < CANT_STOP_SMALLEST_POINTER || address > CANT_STOP_LARGEST_POINTER)
        return 0;
    if (global_originalBytesFromLoader)
        return loaderOriginalBytes((const void*)address, length, out);
    return readMemory(address, out, length);
}

static uint64_t idOfName(const char* text) {
    uint64_t hash = 0xCBF29CE484222325ull;
    for (const unsigned char* at = (const unsigned char*)text; *at; ++at) {
        hash ^= (uint64_t)*at;
        hash *= 0x100000001B3ull;
    }
    return hash;
}

static uint64_t ripTarget(uint64_t at, int displacement, int end) {
    int32_t word = 0;
    if (!at || !readGameBytes(at + (uint64_t)displacement, &word, sizeof(word)))
        return 0;
    return at + (uint64_t)end + (uint64_t)(int64_t)word;
}


#define CANT_STOP_PATTERN_MOST_BYTES 96
#define CANT_STOP_PAIRS              65536

struct ParsedPattern {
    uint8_t  bytes[CANT_STOP_PATTERN_MOST_BYTES];
    uint8_t  care[CANT_STOP_PATTERN_MOST_BYTES];
    int      length;
    int      pairAt;
    int      count;
    uint64_t first;
    int      next;
};

static int parsePattern(const char* text, ParsedPattern* out) {
    out->length = 0;
    out->pairAt = -1;
    int length = 0;
    for (const char* at = text; *at; ) {
        while (*at == ' ') ++at;
        if (!*at) break;
        if (length >= CANT_STOP_PATTERN_MOST_BYTES) return 0;
        if (at[0] == '?' && at[1] == '?') {
            out->bytes[length] = 0;
            out->care[length++] = 0;
            at += 2;
            continue;
        }
        char* stop = nullptr;
        const unsigned long value = strtoul(at, &stop, 16);
        if (!stop || stop == at || value > 0xFF) return 0;
        out->bytes[length] = (uint8_t)value;
        out->care[length++] = 1;
        at = stop;
    }
    for (int i = 0; i + 1 < length && out->pairAt < 0; ++i)
        if (out->care[i] && out->care[i + 1]) out->pairAt = i;
    if (!length || !out->care[0] || out->pairAt < 0) return 0;
    out->length = length;
    return 1;
}

static int bytesMatch(const uint8_t* at, const ParsedPattern* pattern) {
    for (int i = 0; i < pattern->length; ++i)
        if (pattern->care[i] && at[i] != pattern->bytes[i]) return 0;
    return 1;
}

static int codeMatches(uint64_t address, const char* text) {
    ParsedPattern pattern;
    if (!parsePattern(text, &pattern) || !inCode(address)
        || !inCode(address + (uint64_t)pattern.length - 1))
        return 0;
    uint8_t held[CANT_STOP_PATTERN_MOST_BYTES];
    return readGameBytes(address, held, (size_t)pattern.length)
        && bytesMatch(held, &pattern);
}

static const char* foundInstead(uint64_t address) {
    uint8_t game[2] = {};
    uint8_t held[2] = {};
    if (!readGameBytes(address, game, sizeof(game))
        || !readMemory(address, held, sizeof(held)))
        return "nothing that can be read";
    const int jump = game[0] == 0xE9 || (game[0] == 0xFF && game[1] == 0x25);
    if (!global_originalBytesFromLoader)
        return jump ? "a jump, perhaps another mod's hook through the loader, "
                      "which a loader older than v2.0.0 cannot read "
                      "beneath"
                    : "other code";
    if (memcmp(game, held, sizeof(held)) != 0)
        return jump ? "a jump that was not placed through the loader, beneath "
                      "another mod's hook placed through the loader"
                    : "other code, beneath another mod's hook placed through "
                      "the loader";
    return jump ? "a jump that was not placed through the loader"
                : "other code";
}

#define CANT_STOP_SEARCH_BLOCK_BYTES (1024u * 1024u)

static int findPatterns(ParsedPattern* patterns, int count) {
    for (int p = 0; p < count; ++p) {
        patterns[p].count = 0;
        patterns[p].first = 0;
        patterns[p].next = -1;
    }
    int* head = (int*)malloc(CANT_STOP_PAIRS * sizeof(int));
    if (!head) return 0;
    for (int k = 0; k < CANT_STOP_PAIRS; ++k) head[k] = -1;
    for (int p = count - 1; p >= 0; --p) {
        ParsedPattern* one = &patterns[p];
        if (!one->length) continue;
        const int pair = one->bytes[one->pairAt] | (one->bytes[one->pairAt + 1] << 8);
        one->next = head[pair];
        head[pair] = p;
    }

    const uint64_t size = global_textSize;
    const uint64_t margin = CANT_STOP_PATTERN_MOST_BYTES;
    uint8_t* block = (uint8_t*)malloc(CANT_STOP_SEARCH_BLOCK_BYTES + 2 * margin);
    int read = block != nullptr;
    for (uint64_t from = 0; read && from + 1 < size;
         from += CANT_STOP_SEARCH_BLOCK_BYTES) {
        const uint64_t first = from > margin ? from - margin : 0;
        const uint64_t to = from + CANT_STOP_SEARCH_BLOCK_BYTES < size - 1
                          ? from + CANT_STOP_SEARCH_BLOCK_BYTES : size - 1;
        const uint64_t last = to + margin < size ? to + margin : size;
        if (!readGameBytes(global_textBase + first, block, (size_t)(last - first))) {
            read = 0;
            break;
        }
        for (uint64_t i = from; i < to; ++i) {
            const uint8_t* at = block + (i - first);
            for (int p = head[at[0] | (at[1] << 8)]; p >= 0;
                 p = patterns[p].next) {
                ParsedPattern* one = &patterns[p];
                if (i < (uint64_t)one->pairAt) continue;
                const uint64_t start = i - (uint64_t)one->pairAt;
                if (start + (uint64_t)one->length > size
                    || !bytesMatch(block + (start - first), one))
                    continue;
                if (!one->count) one->first = global_textBase + start;
                if (one->count < 2) ++one->count;
            }
        }
    }
    free(block);
    free(head);
    if (!read)
        for (int p = 0; p < count; ++p) patterns[p].count = 0;
    return read;
}

#define CANT_STOP_GROUNDED 5
#define CANT_STOP_NEVER    0x7F

#define CANT_STOP_GROUP_MODIFIERS       0
#define CANT_STOP_GROUP_LOCK_TEXTS      1
#define CANT_STOP_GROUP_LISTEN_MODE     2
#define CANT_STOP_GROUP_HEALTH_BAR      3
#define CANT_STOP_GROUP_WEAPON          4
#define CANT_STOP_GROUP_STATUS_EFFECTS  5
#define CANT_STOP_GROUP_GRAPPLE_PROMPTS 6
#define CANT_STOP_GROUP_HEALTH_AND_AMMO 7
#define CANT_STOP_GROUPS                8

static const char* const groupWhat[CANT_STOP_GROUPS] = {
    "the gameplay modifiers on Grounded",
    "the modifiers page's Grounded lock texts",
    "Listen Mode on Grounded with Infinite Listen Mode Range",
    "the health bar on Grounded",
    "the weapon and ammo display on Grounded",
    "the status effects on Grounded",
    "the grab and strike prompts on Grounded",
    "the health and weapon row on Grounded",
};

struct Place {
    const char* pattern;
    int         byteAt;
    int         group;
    const char* what;
};

#define CANT_STOP_PLACE_TEST_BYTES 7

static const Place partOnePlaces[] = {
    { "0F 95 C1 48 C1 E0 06 83 FB ?? 74 04 84 C9 74 0A", 0x09,
      CANT_STOP_GROUP_MODIFIERS, "the modifiers page's lock" },
    { "0F 85 ?? ?? ?? ?? 48 8B 0D ?? ?? ?? ?? 83 B9 A0 40 00 00 ??", 0x13,
      CANT_STOP_GROUP_MODIFIERS, "the first switch-off after a load" },
    { "E8 ?? ?? ?? ?? 48 8B 0D ?? ?? ?? ?? 83 B9 A0 40 00 00 ??", 0x12,
      CANT_STOP_GROUP_MODIFIERS, "the second switch-off after a load" },
    { "75 24 48 8B 0D ?? ?? ?? ?? 83 B9 A0 40 00 00 ??", 0x0F,
      CANT_STOP_GROUP_MODIFIERS, "the third switch-off after a load" },
    { "83 B8 94 47 00 00 00 75 0D 83 B8 A0 40 00 00 ??", 0x0F,
      CANT_STOP_GROUP_MODIFIERS, "the switch-off every frame" },
    { "48 8B 0D ?? ?? ?? ?? 83 B9 9C 40 00 00 ?? 75 68", 0x0D,
      CANT_STOP_GROUP_LOCK_TEXTS, "the lock text of a modifier bought" },
    { "48 8B 0D ?? ?? ?? ?? 83 B9 9C 40 00 00 ?? 75 6A", 0x0D,
      CANT_STOP_GROUP_LOCK_TEXTS, "the lock text of a modifier for sale" },
    { "48 8B 0D ?? ?? ?? ?? 83 B9 9C 40 00 00 ?? 75 70", 0x0D,
      CANT_STOP_GROUP_LOCK_TEXTS, "the spoken lock text of a modifier bought" },
    { "48 8B 0D ?? ?? ?? ?? 83 B9 9C 40 00 00 ?? 75 61", 0x0D,
      CANT_STOP_GROUP_LOCK_TEXTS, "the spoken lock text of a modifier for sale" },
    { "83 B8 9C 40 00 00 ?? B9 02 00 00 00 74 02 8B CE", 0x06,
      CANT_STOP_GROUP_LISTEN_MODE, "the Listen Mode row's lock" },
    { "83 B8 9C 40 00 00 ?? 75 1A 48 8B 0D ?? ?? ?? ??", 0x06,
      CANT_STOP_GROUP_LISTEN_MODE,
      "Listen Mode set from Enhanced Listen Mode" },
    { "83 B9 9C 40 00 00 ?? 75 11 41 8B C6 40 84 F6 0F 95 C0", 0x06,
      CANT_STOP_GROUP_LISTEN_MODE,
      "Listen Mode set from an accessibility preset" },
    { "83 B9 9C 40 00 00 ?? 75 09 44 39 A9 4C 3F 00 00", 0x06,
      CANT_STOP_GROUP_LISTEN_MODE, "Listen Mode in play" },
    { "83 B8 9C 40 00 00 ?? 74 16 83 B8 94 45 00 00 00", 0x06,
      CANT_STOP_GROUP_HEALTH_BAR, "the health bar every frame" },
    { "83 B8 9C 40 00 00 ?? 74 14 39 88 94 45 00 00 74 08", 0x06,
      CANT_STOP_GROUP_HEALTH_BAR, "the health bar's second part every frame" },
    { "45 33 F6 48 8B C8 48 85 C0 74 3A 48 8B 05 ?? ?? ?? ?? 44 39 B0 34 45 00 "
      "00 74 1F 83 B8 9C 40 00 00 ??", 0x21,
      CANT_STOP_GROUP_HEALTH_BAR, "the health bar at a refresh" },
    { "E8 ?? ?? ?? ?? 48 8B C8 48 85 C0 74 3A 48 8B 05 ?? ?? ?? ?? 44 39 B0 34 "
      "45 00 00 74 1F 83 B8 9C 40 00 00 ??", 0x23,
      CANT_STOP_GROUP_HEALTH_BAR, "the health bar's second part at a refresh" },
    { "83 B8 9C 40 00 00 ?? 75 07 33 C9 E9 ?? ?? ?? ??", 0x06,
      CANT_STOP_GROUP_HEALTH_BAR, "the health bar row's value" },
    { "83 B8 9C 40 00 00 ?? 0F 84 ?? ?? ?? ?? 39 98 94 45 00 00", 0x06,
      CANT_STOP_GROUP_WEAPON, "the weapon panel every frame" },
    { "44 39 B0 38 45 00 00 74 1F 83 B8 9C 40 00 00 ??", 0x0F,
      CANT_STOP_GROUP_WEAPON, "the weapon panel at a refresh" },
    { "83 B8 9C 40 00 00 ?? 74 24 39 98 94 45 00 00 74 08", 0x06,
      CANT_STOP_GROUP_WEAPON, "the shiv count every frame" },
    { "83 B8 9C 40 00 00 ?? 74 23 39 A8 94 45 00 00 74 08", 0x06,
      CANT_STOP_GROUP_WEAPON, "the shiv count as it is set" },
    { "83 BA 9C 40 00 00 ?? 74 78 44 39 B2 94 45 00 00", 0x06,
      CANT_STOP_GROUP_WEAPON, "the shiv count at a refresh" },
    { "83 B8 9C 40 00 00 ?? 74 1E 44 39 B0 94 45 00 00", 0x06,
      CANT_STOP_GROUP_WEAPON, "the counter beside the weapon panel at a refresh" },
    { "74 25 83 B9 9C 40 00 00 ?? 74 1C 4D 85 C9 74 17", 0x08,
      CANT_STOP_GROUP_WEAPON, "the counter beside the weapon panel as it is set" },
    { "8D 6F 02 0F 84 ?? ?? ?? ?? 83 B8 9C 40 00 00 ??", 0x0F,
      CANT_STOP_GROUP_WEAPON, "the key-item icon" },
    { "83 B8 9C 40 00 00 ?? 0F 84 ?? ?? ?? ?? 8B 88 38 45 00 00", 0x06,
      CANT_STOP_GROUP_WEAPON, "the weapon information row's value" },
    { "44 39 B0 3C 45 00 00 74 1F 83 B8 9C 40 00 00 ??", 0x0F,
      CANT_STOP_GROUP_STATUS_EFFECTS, "the status effects at a refresh" },
    { "83 B8 9C 40 00 00 ?? 0F 84 ?? ?? ?? ?? 8B 88 3C 45 00 00", 0x06,
      CANT_STOP_GROUP_STATUS_EFFECTS, "the status effects row's value" },
    { "83 B8 9C 40 00 00 ?? 74 21 39 98 94 45 00 00 74 08", 0x06,
      CANT_STOP_GROUP_GRAPPLE_PROMPTS, "the grab and strike prompts as the HUD is built" },
    { "83 B8 9C 40 00 00 ?? 74 24 39 B8 94 45 00 00 74 08", 0x06,
      CANT_STOP_GROUP_GRAPPLE_PROMPTS, "the grab and strike prompts as their option is set" },
    { "83 B8 9C 40 00 00 ?? 74 19 39 B0 90 45 00 00 74 11", 0x06,
      CANT_STOP_GROUP_GRAPPLE_PROMPTS, "the grab and strike prompts at the HUD toggle key" },
    { "83 B8 9C 40 00 00 ?? 0F 84 ?? ?? ?? ?? 8B 88 44 45 00 00", 0x06,
      CANT_STOP_GROUP_GRAPPLE_PROMPTS, "the grab and strike prompts row's value" },
    { "48 8B 05 ?? ?? ?? ?? 33 C9 83 B8 9C 40 00 00 ??", 0x0F,
      CANT_STOP_GROUP_HEALTH_AND_AMMO, "the health and weapon row's value" },
};

static const Place partTwoPlaces[] = {
    { "83 B8 C8 40 00 00 ?? 74 19 80 3D ?? ?? ?? ?? 00", 0x06,
      CANT_STOP_GROUP_MODIFIERS, "the modifiers page's lock" },
    { "E8 ?? ?? ?? ?? 83 B8 C8 40 00 00 ?? 74 32 33 D2", 0x0B,
      CANT_STOP_GROUP_MODIFIERS, "the switch-off at a new game's start" },
    { "E8 ?? ?? ?? ?? 83 B8 C4 40 00 00 ?? 74 19 33 D2", 0x0B,
      CANT_STOP_GROUP_MODIFIERS, "the switch-off at Continue" },
    { "75 39 33 D2 33 C9 E8 ?? ?? ?? ?? 83 B8 C8 40 00 00 ??", 0x11,
      CANT_STOP_GROUP_MODIFIERS, "the first switch-off after a load" },
    { "0F 85 ?? ?? ?? ?? 33 D2 33 C9 E8 ?? ?? ?? ?? 83 B8 C8 40 00 00 ?? 74 19",
      0x15, CANT_STOP_GROUP_MODIFIERS, "the second switch-off after a load" },
    { "48 BF 79 19 90 71 E1 04 87 EF E9 ?? ?? ?? ?? 33 D2 33 C9 E8 ?? ?? ?? ?? "
      "83 B8 C4 40 00 00 ??", 0x1E,
      CANT_STOP_GROUP_LOCK_TEXTS, "the lock text of a modifier bought" },
    { "48 BF BD BC 09 7D 5D 3E 65 26 E9 ?? ?? ?? ?? 33 D2 33 C9 E8 ?? ?? ?? ?? "
      "83 B8 C4 40 00 00 ??", 0x1E,
      CANT_STOP_GROUP_LOCK_TEXTS, "the lock text of a modifier for sale" },
    { "48 BB 79 19 90 71 E1 04 87 EF E9 ?? ?? ?? ?? 33 D2 33 C9 E8 ?? ?? ?? ?? "
      "83 B8 C4 40 00 00 ??", 0x1E,
      CANT_STOP_GROUP_LOCK_TEXTS, "the spoken lock text of a modifier bought" },
    { "48 BB BD BC 09 7D 5D 3E 65 26 E9 ?? ?? ?? ?? 33 D2 33 C9 E8 ?? ?? ?? ?? "
      "83 B8 C4 40 00 00 ??", 0x1E,
      CANT_STOP_GROUP_LOCK_TEXTS, "the spoken lock text of a modifier for sale" },
    { "83 B8 C4 40 00 00 ?? B8 02 00 00 00 0F 84 ?? ?? ?? ??", 0x06,
      CANT_STOP_GROUP_LISTEN_MODE, "the Listen Mode row's lock" },
    { "83 B8 C4 40 00 00 ?? 75 1E E8 ?? ?? ?? ?? 33 D2", 0x06,
      CANT_STOP_GROUP_LISTEN_MODE,
      "Listen Mode set from Enhanced Listen Mode" },
    { "83 B8 C4 40 00 00 ?? 75 20 E8 ?? ?? ?? ?? 33 D2 33 C9 44 39 B8 70 3F 00 "
      "00", 0x06,
      CANT_STOP_GROUP_LISTEN_MODE,
      "Listen Mode set from an accessibility preset" },
    { "E8 ?? ?? ?? ?? 83 B8 C4 40 00 00 ?? 75 12 33 D2", 0x0B,
      CANT_STOP_GROUP_LISTEN_MODE, "Listen Mode in play" },
    { "83 B8 C4 40 00 00 ?? 75 28 E8 ?? ?? ?? ?? 84 C0", 0x06,
      CANT_STOP_GROUP_LISTEN_MODE, "No Return's Listen Mode reveals" },
    { "C5 78 29 5C 24 30 E8 ?? ?? ?? ?? 83 B8 B4 45 00 00 00 74 31 33 D2 33 C9 "
      "E8 ?? ?? ?? ?? 83 B8 C4 40 00 00 ??", 0x23,
      CANT_STOP_GROUP_HEALTH_BAR, "the health bar every frame" },
    { "33 C9 E8 ?? ?? ?? ?? 83 B8 B4 45 00 00 00 74 31 33 D2 33 C9 E8 ?? ?? ?? "
      "?? 83 B8 C4 40 00 00 ??", 0x1F,
      CANT_STOP_GROUP_HEALTH_BAR, "the health bar's second part every frame" },
    { "83 B8 C4 40 00 00 ?? 74 1F 33 D2 33 C9 E8 ?? ?? ?? ?? 83 B8 3C 46 00 00 "
      "00 74 09 83 B8 38 46 00 00 00 74 04 B2 01 EB 02 33 D2 48 8B 03 48 8B CB "
      "FF 90 E8 02 00 00 48 8B 9E D0 04 00 00", 0x06,
      CANT_STOP_GROUP_HEALTH_BAR, "the health bar at a refresh" },
    { "83 B8 C4 40 00 00 ?? 74 1F 33 D2 33 C9 E8 ?? ?? ?? ?? 83 B8 3C 46 00 00 "
      "00 74 09 83 B8 38 46 00 00 00 74 04 B2 01 EB 02 33 D2 48 8B 03 48 8B CB "
      "FF 90 E8 02 00 00 48 8B CE", 0x06,
      CANT_STOP_GROUP_HEALTH_BAR, "the health bar's second part at a refresh" },
    { "8B 83 CC 45 00 00 E9 ?? ?? ?? ?? 83 BB C4 40 00 00 ??", 0x11,
      CANT_STOP_GROUP_HEALTH_BAR, "the health bar row's value" },
    { "C6 43 32 01 90 E8 ?? ?? ?? ?? 83 B8 B8 45 00 00 00 74 31 33 D2 33 C9 E8 "
      "?? ?? ?? ?? 83 B8 C4 40 00 00 ??", 0x22,
      CANT_STOP_GROUP_WEAPON, "the weapon panel every frame" },
    { "33 C9 90 E8 ?? ?? ?? ?? 83 B8 B8 45 00 00 00 74 31 33 D2 33 C9 E8 ?? ?? "
      "?? ?? 83 B8 C4 40 00 00 ??", 0x20,
      CANT_STOP_GROUP_WEAPON, "the weapon panel at a refresh" },
    { "E8 ?? ?? ?? ?? 83 B8 C4 40 00 00 ?? 74 3E 33 D2", 0x0B,
      CANT_STOP_GROUP_WEAPON, "the shiv count as it is set" },
    { "E8 ?? ?? ?? ?? 83 B8 C4 40 00 00 ?? 74 64 33 D2", 0x0B,
      CANT_STOP_GROUP_WEAPON, "the shiv count at a refresh" },
    { "E8 ?? ?? ?? ?? 83 B8 C4 40 00 00 ?? 74 27 33 D2", 0x0B,
      CANT_STOP_GROUP_WEAPON, "the counter beside the weapon panel at a refresh" },
    { "83 B8 C4 40 00 00 ?? 74 07 85 ED 0F 9F C2 EB 02", 0x06,
      CANT_STOP_GROUP_WEAPON, "the counter beside the weapon panel at its update" },
    { "83 B8 C4 40 00 00 ?? 74 07 85 FF 0F 9F C2 EB 02", 0x06,
      CANT_STOP_GROUP_WEAPON, "the counter beside the weapon panel every frame" },
    { "83 B8 C4 40 00 00 ?? 74 07 85 F6 0F 9F C2 EB 02", 0x06,
      CANT_STOP_GROUP_WEAPON, "the counter beside the weapon panel as it is set" },
    { "83 B8 C4 40 00 00 ?? 0F 84 ?? ?? ?? ?? 33 D2 33 C9", 0x06,
      CANT_STOP_GROUP_WEAPON, "the key-item icon" },
    { "8B 83 94 49 00 00 E9 ?? ?? ?? ?? 83 BB C4 40 00 00 ??", 0x11,
      CANT_STOP_GROUP_WEAPON, "the weapon information row's value" },
    { "83 B8 BC 45 00 00 00 74 31 33 D2 33 C9 E8 ?? ?? ?? ?? 83 B8 C4 40 00 00 "
      "??", 0x18,
      CANT_STOP_GROUP_STATUS_EFFECTS, "the status effects at a refresh" },
    { "0F 85 ?? ?? ?? ?? 83 BB C4 40 00 00 ?? 75 09 33 D2", 0x0C,
      CANT_STOP_GROUP_STATUS_EFFECTS, "the status effects row's value" },
    { "E8 ?? ?? ?? ?? 83 B8 C4 40 00 00 ?? 74 38 33 D2", 0x0B,
      CANT_STOP_GROUP_GRAPPLE_PROMPTS, "the grab and strike prompts as the HUD is built" },
    { "E8 ?? ?? ?? ?? 83 B8 C4 40 00 00 ?? 74 31 33 D2", 0x0B,
      CANT_STOP_GROUP_GRAPPLE_PROMPTS, "the grab and strike prompts at the HUD toggle key" },
    { "0F B6 83 A2 41 00 00 E9 ?? ?? ?? ?? 83 BB C4 40 00 00 ??", 0x12,
      CANT_STOP_GROUP_GRAPPLE_PROMPTS, "the grab and strike prompts row's value" },
    { "83 BB C4 40 00 00 ?? 74 27 83 BB B4 45 00 00 00", 0x06,
      CANT_STOP_GROUP_HEALTH_AND_AMMO, "the health and weapon row's value" },
};

#define CANT_STOP_PLACES_MOST 48

struct GameCode {
    const char* gameInfo;
    int         gameInfoAt;
    const char* rows;
    int         rowsJumpAt;
    const char* rowsExit;
    int         rowIdInRow;
    const char* marks;
    int         marksSiteAt;
    const char* slowMotionMark;
    const char* listenRange;
    unsigned    listenRangeAt;
    unsigned    difficultyAt;
    unsigned    secondDifficultyAt;
    const char* runTest;
    int         runKindTestAt;
};

#define CANT_STOP_RUN_KIND_DAILY 2

#define CANT_STOP_MARKS_SPAN 0x100

static const GameCode partOneCode = {
    "48 83 EC 28 E8 ?? ?? ?? ?? 84 C0 74 1D 48 8B 05 ?? ?? ?? ?? 83 B8 94 47 "
    "00 00 00 75 0D 83 B8 A0 40 00 00", 0x0D,
    "E8 ?? ?? ?? ?? 33 FF 83 B8 9C 40 00 00 05 40 0F 94 C7 8D 04 3E E9", 0x15,
    "48 8B 5C 24 38 48 8B 6C 24 40", 1,
    "39 A8 3C 48 00 00 74 04 80 4B 01 10 48 8B 5C 24 30", 0x0C,
    "40 38 A8 CD 3F 00 00 74 03 80 0B 01",
    "44 38 A0 D8 3F 00 00 75 09 48 8B 8E", 0x3FD8,
    0x409C, 0x40A0,
    nullptr, 0,
};

static const GameCode partTwoCode = {
    "33 D2 33 C9 E8 ?? ?? ?? ?? 48 63 A8 38 48 00 00 83 FD FF", 0x04,
    "33 D2 33 C9 E8 ?? ?? ?? ?? 33 C9 83 B8 C4 40 00 00 05 0F 94 C1 8D 41 01 "
    "E9", 0x18,
    "48 8B 8C 24 90 00 00 00 48 33 CC", 0,
    "83 B8 0C 49 00 00 00 74 04 80 4B 01 10 48 8B 5C 24 38", 0x0D,
    "80 B8 F1 3F 00 00 00 74 03 80 0B 01",
    "80 B8 FC 3F 00 00 00 75 09 48 8B 8F", 0x3FFC,
    0x40C4, 0,
    "80 3D ?? ?? ?? ?? 00 74 09 83 3D ?? ?? ?? ?? 02 74 07", 0x09,
};

static const char* const partTwoTableGetter =
    "8B C1 48 8D 0D ?? ?? ?? ?? 48 8B 04 C1 C3";

#define CANT_STOP_CODE_GAME_INFO    0
#define CANT_STOP_CODE_ROWS         1
#define CANT_STOP_CODE_MARKS        2
#define CANT_STOP_CODE_SLOW_MOTION  3
#define CANT_STOP_CODE_LISTEN_RANGE 4
#define CANT_STOP_CODE_RUN_TEST     5
#define CANT_STOP_CODES             6

#define CANT_STOP_PART_ONE_STAMP 0x685BEBE1u
#define CANT_STOP_PART_TWO_STAMP 0x687DF976u

#define CANT_STOP_GAME_NEITHER  0
#define CANT_STOP_GAME_PART_ONE 1
#define CANT_STOP_GAME_PART_TWO 2

static int             global_game = CANT_STOP_GAME_NEITHER;
static const Place*    global_places = nullptr;
static int             global_placeCount = 0;
static const GameCode* global_code = nullptr;

static uint64_t global_placeAt[CANT_STOP_PLACES_MOST];
static int      global_placeChanged[CANT_STOP_PLACES_MOST];

static int           global_groupFound[CANT_STOP_GROUPS];
static int           global_groupFaulted[CANT_STOP_GROUPS];
static volatile LONG global_groupApplied[CANT_STOP_GROUPS];
static volatile LONG global_groupChanges = 0;


static uint64_t global_gameInfoPointer = 0;
static int      global_listenRangeKnown = 0;

static uint64_t gameInfo(void) {
    uint64_t info = 0;
    return global_gameInfoPointer && readQword(global_gameInfoPointer, &info)
         ? info : 0;
}

static int isGrounded(void) {
    const uint64_t info = gameInfo();
    if (!info || !global_code) return 0;
    unsigned int difficulty = 0;
    if (readDword(info + global_code->difficultyAt, &difficulty)
        && difficulty == CANT_STOP_GROUNDED)
        return 1;
    return global_code->secondDifficultyAt
        && readDword(info + global_code->secondDifficultyAt, &difficulty)
        && difficulty == CANT_STOP_GROUNDED;
}

static int listenRangeOn(void) {
    const uint64_t info = gameInfo();
    unsigned char on = 0;
    return info && global_listenRangeKnown
        && readByte(info + global_code->listenRangeAt, &on) && on != 0;
}

#define CANT_STOP_HOOK_ROWS  0x1u
#define CANT_STOP_HOOK_MARKS 0x2u
#define CANT_STOP_HOOK_TICK  0x4u

static unsigned global_hooksPlaced = 0;

static uint64_t global_noReturnAt = 0;
static uint64_t global_runKindAt = 0;

static int dailyRunNow(void) {
    if (global_game != CANT_STOP_GAME_PART_TWO) return 0;
    unsigned char noReturn = 0;
    unsigned int runKind = 0;
    if (!(global_hooksPlaced & CANT_STOP_HOOK_TICK) || !global_noReturnAt
        || !readByte(global_noReturnAt, &noReturn)
        || !readDword(global_runKindAt, &runKind))
        return 1;
    return noReturn && runKind == CANT_STOP_RUN_KIND_DAILY;
}


struct Settings {
    int groundedModifiers;
    int groundedHud;
    int healthAndWeapon;
    int statusEffects;
    int grapplePrompts;
};

static volatile Settings global_set = {};

static int readSetting(const char* key) {
    return GetPrivateProfileIntA("settings", key, 1, global_iniPath) != 0;
}

static void readSettings(void) {
    Settings s = {};
    s.groundedModifiers = readSetting("groundedModifiers");
    s.groundedHud = readSetting("groundedHud");
    s.healthAndWeapon = readSetting("groundedHealthAndWeapon");
    s.statusEffects = readSetting("groundedStatusEffects");
    s.grapplePrompts = readSetting("groundedGrapplePrompts");
    memcpy((void*)&global_set, &s, sizeof(s));
}

#define CANT_STOP_SETTINGS_LOOK_EVERY_MS 250u

static FILETIME global_iniReadAt;
static FILETIME global_iniSettlingAt;
static int      global_iniSettling = 0;
static DWORD    global_lastLookAt = 0;

static int iniWrittenAt(FILETIME* out) {
    WIN32_FILE_ATTRIBUTE_DATA about;
    if (!GetFileAttributesExA(global_iniPath, GetFileExInfoStandard, &about))
        return 0;
    *out = about.ftLastWriteTime;
    return 1;
}

static int sameTime(const FILETIME* a, const FILETIME* b) {
    return a->dwLowDateTime  == b->dwLowDateTime
        && a->dwHighDateTime == b->dwHighDateTime;
}

static void lookForNewSettings(void) {
    const DWORD now = GetTickCount();
    if (now - global_lastLookAt < CANT_STOP_SETTINGS_LOOK_EVERY_MS) return;
    global_lastLookAt = now;

    FILETIME written;
    if (!iniWrittenAt(&written)) return;
    if (sameTime(&written, &global_iniReadAt)) {
        global_iniSettling = 0;
        return;
    }
    if (!global_iniSettling || !sameTime(&written, &global_iniSettlingAt)) {
        global_iniSettlingAt = written;
        global_iniSettling = 1;
        return;
    }
    global_iniReadAt = written;
    global_iniSettling = 0;
    readSettings();
}


static void changeGroup(int group, int on) {
    static const uint8_t grounded[1] = { CANT_STOP_GROUNDED };
    static const uint8_t never[1] = { CANT_STOP_NEVER };
    int written[CANT_STOP_PLACES_MOST] = {};
    int refused = 0;
    for (int p = 0; p < global_placeCount && !refused; ++p) {
        if (global_places[p].group != group || global_placeChanged[p] == on)
            continue;
        if (loaderPatch((void*)global_placeAt[p], on ? never : grounded, 1,
                        on ? grounded : never)) {
            global_placeChanged[p] = on;
            written[p] = 1;
        } else {
            refused = 1;
        }
    }
    if (!refused) {
        InterlockedExchange(&global_groupApplied[group], on);
        InterlockedIncrement(&global_groupChanges);
        return;
    }
    for (int p = 0; p < global_placeCount; ++p) {
        if (!written[p]) continue;
        if (loaderPatch((void*)global_placeAt[p], on ? grounded : never, 1,
                        on ? never : grounded))
            global_placeChanged[p] = !on;
    }
    int anyChanged = 0;
    for (int p = 0; p < global_placeCount; ++p)
        if (global_places[p].group == group && global_placeChanged[p])
            anyChanged = 1;
    InterlockedExchange(&global_groupApplied[group], anyChanged);
    global_groupFaulted[group] = 1;
    writeLog("the loader refused a change to the game's code for %s, so that "
             "code is left %s until the game is started again",
             groupWhat[group],
             anyChanged ? "with some of its places still changed"
                        : "as the game has it");
}

static int groupUsable(int group) {
    return global_groupFound[group] && !global_groupFaulted[group];
}

static int groupWanted(int group) {
    const int hud = global_set.groundedHud;
    switch (group) {
    case CANT_STOP_GROUP_MODIFIERS:
    case CANT_STOP_GROUP_LOCK_TEXTS:
        return global_set.groundedModifiers;
    case CANT_STOP_GROUP_LISTEN_MODE:
        return global_set.groundedModifiers
            && global_groupApplied[CANT_STOP_GROUP_MODIFIERS] && listenRangeOn();
    case CANT_STOP_GROUP_HEALTH_BAR:
    case CANT_STOP_GROUP_WEAPON:
        return hud && global_set.healthAndWeapon
            && groupUsable(CANT_STOP_GROUP_HEALTH_BAR)
            && groupUsable(CANT_STOP_GROUP_WEAPON);
    case CANT_STOP_GROUP_STATUS_EFFECTS:
        return hud && global_set.statusEffects;
    case CANT_STOP_GROUP_GRAPPLE_PROMPTS:
        return hud && global_set.grapplePrompts;
    case CANT_STOP_GROUP_HEALTH_AND_AMMO:
        return hud && global_groupApplied[CANT_STOP_GROUP_HEALTH_BAR]
            && global_groupApplied[CANT_STOP_GROUP_WEAPON];
    default:
        return 0;
    }
}

static void applyGroups(void) {
    const int daily = dailyRunNow();
    for (int g = 0; g < CANT_STOP_GROUPS; ++g) {
        if (!global_groupFound[g] || global_groupFaulted[g]) continue;
        const int want = !daily && groupWanted(g);
        if (want != (int)global_groupApplied[g]) changeGroup(g, want);
    }
}


#define CANT_STOP_HUD_ROWS    5
#define CANT_STOP_ROW_OFFERED 1
#define CANT_STOP_ROW_LOCKED  2

static const char* const hudRowName[CANT_STOP_HUD_ROWS] = {
    "health-bar-display", "health-ammo-display", "weapon-info-display",
    "status-effects-display", "grapple-prompts",
};
static const int hudRowGroup[CANT_STOP_HUD_ROWS] = {
    CANT_STOP_GROUP_HEALTH_BAR, CANT_STOP_GROUP_HEALTH_AND_AMMO,
    CANT_STOP_GROUP_WEAPON, CANT_STOP_GROUP_STATUS_EFFECTS,
    CANT_STOP_GROUP_GRAPPLE_PROMPTS,
};

static uint64_t      global_hudRowId[CANT_STOP_HUD_ROWS];
static volatile LONG global_rowsUnlocked = 0;

static void rowAnswered(void* registers, void*) {
    if ((uint32_t)loaderHookRegister(registers, LOADER_REGISTER_RAX)
        != (uint32_t)CANT_STOP_ROW_LOCKED)
        return;
    uint64_t id = loaderHookRegister(registers, LOADER_REGISTER_RBX);
    if (global_code->rowIdInRow && !readQword(id + 8, &id)) return;
    for (int r = 0; r < CANT_STOP_HUD_ROWS; ++r) {
        if (id != global_hudRowId[r]) continue;
        if (global_groupApplied[hudRowGroup[r]]
            && loaderHookSetRegister(registers, LOADER_REGISTER_RAX,
                                     CANT_STOP_ROW_OFFERED))
            InterlockedIncrement(&global_rowsUnlocked);
        return;
    }
}


#define CANT_STOP_SLOW_MOTION_MARK 0x01u

static volatile LONG global_groundedMarks = 0;
static volatile LONG global_marksCleared = 0;

static void marksBuilt(void* registers, void*) {
    if (!isGrounded() || dailyRunNow()) return;
    InterlockedIncrement(&global_groundedMarks);
    const uint64_t marks = loaderHookRegister(registers, LOADER_REGISTER_RBX);
    unsigned char held = 0;
    if (!readByte(marks, &held) || !(held & CANT_STOP_SLOW_MOTION_MARK)) return;
    if (writeByte(marks, (unsigned char)(held & ~CANT_STOP_SLOW_MOTION_MARK)))
        InterlockedIncrement(&global_marksCleared);
}


static const char* const listenerUpdateSignature =
    "void __cdecl ScriptManager::ListenerUpdate(void)";

static void gameTick(void*, void*) {
    lookForNewSettings();
    applyGroups();
}


extern "C" __declspec(dllexport) int YouCantStopThisHudShown(void) {
    if (!global_groupApplied[CANT_STOP_GROUP_HEALTH_BAR]
        && !global_groupApplied[CANT_STOP_GROUP_WEAPON]
        && !global_groupApplied[CANT_STOP_GROUP_STATUS_EFFECTS]
        && !global_groupApplied[CANT_STOP_GROUP_GRAPPLE_PROMPTS])
        return 0;
    return isGrounded() && !dailyRunNow();
}

#define CANT_STOP_HUD_PART_HEALTH_BAR      0x1u
#define CANT_STOP_HUD_PART_WEAPON          0x2u
#define CANT_STOP_HUD_PART_STATUS_EFFECTS  0x4u
#define CANT_STOP_HUD_PART_GRAPPLE_PROMPTS 0x8u

extern "C" __declspec(dllexport) unsigned int YouCantStopThisHudPartsShown(void) {
    if (!global_set.groundedHud || !isGrounded() || dailyRunNow()) return 0;
    unsigned int parts = 0;
    if (global_groupApplied[CANT_STOP_GROUP_HEALTH_BAR]
        && global_groupApplied[CANT_STOP_GROUP_WEAPON])
        parts |= CANT_STOP_HUD_PART_HEALTH_BAR | CANT_STOP_HUD_PART_WEAPON;
    if (global_groupApplied[CANT_STOP_GROUP_STATUS_EFFECTS])
        parts |= CANT_STOP_HUD_PART_STATUS_EFFECTS;
    if (global_groupApplied[CANT_STOP_GROUP_GRAPPLE_PROMPTS])
        parts |= CANT_STOP_HUD_PART_GRAPPLE_PROMPTS;
    return parts;
}

#define CANT_STOP_SETTING_MODIFIERS         0x01u
#define CANT_STOP_SETTING_HUD               0x02u
#define CANT_STOP_SETTING_HEALTH_AND_WEAPON 0x0Cu
#define CANT_STOP_SETTING_STATUS_EFFECTS    0x10u
#define CANT_STOP_SETTING_GRAPPLE_PROMPTS   0x20u

struct YouCantStopThisView {
    uint32_t size;
    uint32_t game;
    uint32_t settings;
    uint32_t groupsFound;
    uint32_t groupsApplied;
    uint32_t groupsFaulted;
    uint32_t hooks;
    uint32_t places;
    uint32_t placesFound;
    uint32_t placesChanged;
    uint32_t grounded;
    uint32_t listenRange;
    uint32_t groupChanges;
    uint32_t rowsUnlocked;
    uint32_t groundedMarks;
    uint32_t marksCleared;
};

extern "C" TLOU_PLUGIN_EXPORT int YouCantStopThisDescribe(YouCantStopThisView* view) {
    if (!view || view->size != (uint32_t)sizeof(YouCantStopThisView)) return 0;
    memset(view, 0, sizeof(*view));
    view->size = (uint32_t)sizeof(YouCantStopThisView);
    view->game = (uint32_t)global_game;
    view->settings =
        (global_set.groundedModifiers ? CANT_STOP_SETTING_MODIFIERS : 0u)
        | (global_set.groundedHud ? CANT_STOP_SETTING_HUD : 0u)
        | (global_set.healthAndWeapon ? CANT_STOP_SETTING_HEALTH_AND_WEAPON : 0u)
        | (global_set.statusEffects ? CANT_STOP_SETTING_STATUS_EFFECTS : 0u)
        | (global_set.grapplePrompts ? CANT_STOP_SETTING_GRAPPLE_PROMPTS : 0u);
    for (int g = 0; g < CANT_STOP_GROUPS; ++g) {
        if (global_groupFound[g]) view->groupsFound |= 1u << g;
        if (global_groupApplied[g]) view->groupsApplied |= 1u << g;
        if (global_groupFaulted[g]) view->groupsFaulted |= 1u << g;
    }
    view->hooks = global_hooksPlaced;
    view->places = (uint32_t)global_placeCount;
    for (int p = 0; p < global_placeCount; ++p) {
        if (global_placeAt[p]) ++view->placesFound;
        if (global_placeChanged[p]) ++view->placesChanged;
    }
    view->grounded = (uint32_t)isGrounded();
    view->listenRange = (uint32_t)listenRangeOn();
    view->groupChanges = (uint32_t)global_groupChanges;
    view->rowsUnlocked = (uint32_t)global_rowsUnlocked;
    view->groundedMarks = (uint32_t)global_groundedMarks;
    view->marksCleared = (uint32_t)global_marksCleared;
    return 1;
}


static void addToList(char* out, size_t room, const char* word) {
    const size_t used = strlen(out);
    if (used + 3 >= room) return;
    _snprintf_s(out + used, room - used, _TRUNCATE, "%s%s", used ? "; " : "",
                word);
}

static int gameOfProcess(void) {
    const uint32_t stamp = loaderGameTimeDateStamp();
    if (stamp == CANT_STOP_PART_ONE_STAMP) return CANT_STOP_GAME_PART_ONE;
    if (stamp == CANT_STOP_PART_TWO_STAMP) return CANT_STOP_GAME_PART_TWO;
    const char* exe = loaderGameExeName();
    if (!exe) return CANT_STOP_GAME_NEITHER;
    if (_stricmp(exe, "tlou-ii.exe") == 0 || _stricmp(exe, "tlou-ii-l.exe") == 0)
        return CANT_STOP_GAME_PART_TWO;
    if (_stricmp(exe, "tlou-i.exe") == 0 || _stricmp(exe, "tlou-i-l.exe") == 0)
        return CANT_STOP_GAME_PART_ONE;
    return CANT_STOP_GAME_NEITHER;
}

static uint64_t onlyPlace(const ParsedPattern* pattern) {
    return pattern->count == 1 ? pattern->first : 0;
}

static int findTheGame(void) {
    const int codes = global_placeCount + CANT_STOP_CODES;
    ParsedPattern* patterns = (ParsedPattern*)calloc((size_t)codes,
                                                     sizeof(ParsedPattern));
    if (!patterns) {
        writeLog("there was no memory to search the game's code, so "
                 "You Can't Stop This does nothing");
        return 0;
    }
    for (int p = 0; p < global_placeCount; ++p)
        parsePattern(global_places[p].pattern, &patterns[p]);
    const GameCode* c = global_code;
    ParsedPattern* code = patterns + global_placeCount;
    parsePattern(c->gameInfo, &code[CANT_STOP_CODE_GAME_INFO]);
    parsePattern(c->rows, &code[CANT_STOP_CODE_ROWS]);
    parsePattern(c->marks, &code[CANT_STOP_CODE_MARKS]);
    parsePattern(c->slowMotionMark, &code[CANT_STOP_CODE_SLOW_MOTION]);
    parsePattern(c->listenRange, &code[CANT_STOP_CODE_LISTEN_RANGE]);
    if (c->runTest) parsePattern(c->runTest, &code[CANT_STOP_CODE_RUN_TEST]);
    if (!findPatterns(patterns, codes)) {
        free(patterns);
        writeLog("the game's code could not be searched, so You Can't Stop This "
                 "does nothing");
        return 0;
    }

    char missed[CANT_STOP_GROUPS][2048] = {};
    for (int p = 0; p < global_placeCount; ++p) {
        const Place* place = &global_places[p];
        const uint64_t at = onlyPlace(&patterns[p]);
        const uint64_t byte = at ? at + (uint64_t)place->byteAt : 0;
        const uint64_t test = byte - (CANT_STOP_PLACE_TEST_BYTES - 1);
        uint8_t game[CANT_STOP_PLACE_TEST_BYTES];
        uint8_t held[CANT_STOP_PLACE_TEST_BYTES];
        char word[256];
        if (!byte || !readGameBytes(test, game, sizeof(game))
            || !readMemory(test, held, sizeof(held))) {
            formatInto(word, sizeof(word), "%s was not found in the game's code "
                       "as expected", place->what);
        } else if (held[CANT_STOP_PLACE_TEST_BYTES - 1] == CANT_STOP_NEVER) {
            formatInto(word, sizeof(word), "%s holds %u already, written by "
                       "another plugin", place->what, (unsigned)CANT_STOP_NEVER);
        } else if (memcmp(game, held, sizeof(held)) != 0) {
            formatInto(word, sizeof(word), "%s is under another mod's hook or "
                       "change, placed through the loader, so it is not changed",
                       place->what);
        } else if (held[CANT_STOP_PLACE_TEST_BYTES - 1] == CANT_STOP_GROUNDED) {
            global_placeAt[p] = byte;
            continue;
        } else {
            formatInto(word, sizeof(word), "%s holds %u where the game has %u, "
                       "so it is not changed", place->what,
                       (unsigned)held[CANT_STOP_PLACE_TEST_BYTES - 1],
                       (unsigned)CANT_STOP_GROUNDED);
        }
        addToList(missed[place->group], sizeof(missed[place->group]), word);
    }

    const uint64_t infoAt = onlyPlace(&code[CANT_STOP_CODE_GAME_INFO]);
    uint64_t pointer = 0;
    if (infoAt && global_game == CANT_STOP_GAME_PART_ONE) {
        pointer = ripTarget(infoAt + (uint64_t)c->gameInfoAt, 3, 7);
    } else if (infoAt) {
        const uint64_t getter = ripTarget(infoAt + (uint64_t)c->gameInfoAt, 1, 5);
        if (codeMatches(getter, partTwoTableGetter))
            pointer = ripTarget(getter + 2, 3, 7);
    }
    if (inData(pointer)) global_gameInfoPointer = pointer;
    else
        writeLog("the game's information block was not found where expected, "
                 "so %s stays as the game has it, a Grounded save made with "
                 "Slow Motion on keeps the slow-motion mark, and "
                 "Can't Deny That View is told the HUD is not shown",
                 groupWhat[CANT_STOP_GROUP_LISTEN_MODE]);
    global_listenRangeKnown = global_gameInfoPointer
                           && onlyPlace(&code[CANT_STOP_CODE_LISTEN_RANGE]);
    if (!global_listenRangeKnown && global_gameInfoPointer)
        addToList(missed[CANT_STOP_GROUP_LISTEN_MODE],
                  sizeof(missed[CANT_STOP_GROUP_LISTEN_MODE]),
                  "Listen Mode's test of Infinite Listen Mode Range was not "
                  "found in the game's code as expected");

    if (c->runTest) {
        const uint64_t test = onlyPlace(&code[CANT_STOP_CODE_RUN_TEST]);
        const uint64_t noReturn = test ? ripTarget(test, 2, 7) : 0;
        const uint64_t runKind =
            test ? ripTarget(test + (uint64_t)c->runKindTestAt, 2, 7) : 0;
        if (inData(noReturn) && inData(runKind)) {
            global_noReturnAt = noReturn;
            global_runKindAt = runKind;
        } else {
            writeLog("the game's test of No Return's daily run was not found in "
                     "the game's code as expected, so You Can't Stop This takes "
                     "every playthrough for a daily run and changes nothing");
        }
    }

    for (int g = 0; g < CANT_STOP_GROUPS; ++g) {
        if (g == CANT_STOP_GROUP_LISTEN_MODE && !global_gameInfoPointer) continue;
        global_groupFound[g] = !missed[g][0];
        if (missed[g][0])
            writeLog("%s is left as it is, since %s", groupWhat[g], missed[g]);
    }

    const uint64_t rows = onlyPlace(&code[CANT_STOP_CODE_ROWS]);
    const uint64_t rowsExit = rows ? ripTarget(rows + (uint64_t)c->rowsJumpAt, 1, 5)
                                   : 0;
    const int anyHud = global_groupFound[CANT_STOP_GROUP_HEALTH_BAR]
                    || global_groupFound[CANT_STOP_GROUP_WEAPON]
                    || global_groupFound[CANT_STOP_GROUP_STATUS_EFFECTS]
                    || global_groupFound[CANT_STOP_GROUP_GRAPPLE_PROMPTS];
    if (anyHud) {
        if (!inCode(rowsExit))
            writeLog("the Options rows' availability was not found in the "
                     "game's code as expected, so the HUD rows stay locked on "
                     "Grounded");
        else if (!codeMatches(rowsExit, c->rowsExit))
            writeLog("the Options rows' availability was not found in the "
                     "game's code as expected: its common exit holds %s, so "
                     "the HUD rows stay locked on Grounded",
                     foundInstead(rowsExit));
        else if (!loaderHookAddress("YouCantStopThis_Rows", rowsExit,
                                    rowAnswered, nullptr))
            writeLog("the loader refused the hook on the Options rows' "
                     "availability, so the HUD rows stay locked on Grounded");
        else
            global_hooksPlaced |= CANT_STOP_HOOK_ROWS;
    }

    const uint64_t marks = onlyPlace(&code[CANT_STOP_CODE_MARKS]);
    const uint64_t slowMotion = onlyPlace(&code[CANT_STOP_CODE_SLOW_MOTION]);
    const uint64_t marksSite = marks ? marks + (uint64_t)c->marksSiteAt : 0;
    if (global_gameInfoPointer) {
        if (!marksSite || !slowMotion || slowMotion >= marksSite
            || marksSite - slowMotion > CANT_STOP_MARKS_SPAN)
            writeLog("the saves' marks were not found in the game's code as "
                     "expected, so a Grounded save made with Slow Motion on "
                     "keeps the slow-motion mark");
        else if (!loaderHookAddress("YouCantStopThis_SaveMarks", marksSite,
                                    marksBuilt, nullptr))
            writeLog("the loader refused the hook on the saves' marks, so a "
                     "Grounded save made with Slow Motion on keeps the "
                     "slow-motion mark");
        else
            global_hooksPlaced |= CANT_STOP_HOOK_MARKS;
    }
    free(patterns);
    return 1;
}


extern "C" TLOU_PLUGIN_EXPORT const char* PluginName(void) { return "You Can't Stop This"; }
extern "C" TLOU_PLUGIN_EXPORT const char* PluginVersion(void) { return "v1.0.0"; }
extern "C" TLOU_PLUGIN_EXPORT const char* PluginAuthor(void)  { return "mwith77"; }

extern "C" TLOU_PLUGIN_EXPORT int SupportsGame(LoaderHandle) { return 1; }

static volatile LONG global_initCalled = 0;

static DWORD WINAPI standalone(LPVOID) {
    Sleep(2000);
    if (!global_initCalled)
        writeLog("no loader present; nothing can be hooked");
    return 0;
}

static void pathsFrom(const char* modFolder) {
    formatInto(global_iniPath, sizeof(global_iniPath), "%s\\%s.ini", modFolder,
               modBaseName);
    formatInto(global_logPath, sizeof(global_logPath), "%s\\%s.log",
               modFolder, modBaseName);
}

extern "C" TLOU_PLUGIN_EXPORT int Init(LoaderHandle loader) {
    InterlockedExchange(&global_initCalled, 1);
    if (!loaderBind(loader)) return 0;
    loaderWatchBadArguments(PluginName());
    global_originalBytesFromLoader = loaderResolved("LoaderOriginalBytes");

    const char* folder = loaderModFolder();
    if (folder && *folder) pathsFrom(folder);

    writeDefaultSettings((HMODULE)&__ImageBase, global_iniPath);
    iniWrittenAt(&global_iniReadAt);
    readSettings();

    global_moduleBase = loaderGameModuleBase();
    global_moduleSize = loaderGameModuleSize();
    global_textBase = loaderGameTextBase();
    global_textSize = loaderGameTextSize();
    if (!global_moduleBase || !global_textSize) {
        writeLog("the loader did not give the game's place in memory, so "
                 "You Can't Stop This does nothing");
        return 0;
    }
    global_game = gameOfProcess();
    if (global_game == CANT_STOP_GAME_PART_ONE) {
        global_places = partOnePlaces;
        global_placeCount = (int)(sizeof(partOnePlaces) / sizeof(partOnePlaces[0]));
        global_code = &partOneCode;
    } else if (global_game == CANT_STOP_GAME_PART_TWO) {
        global_places = partTwoPlaces;
        global_placeCount = (int)(sizeof(partTwoPlaces) / sizeof(partTwoPlaces[0]));
        global_code = &partTwoCode;
    } else {
        const char* exe = loaderGameExeName();
        const uint32_t stamp = loaderGameTimeDateStamp();
        char game[96], built[48];
        if (!exe || !exe[0] || !formatInto(game, sizeof(game), "the game, %s,",
                                           exe))
            formatInto(game, sizeof(game), "the game");
        if (stamp) writeStampDate(built, sizeof(built), stamp);
        else formatInto(built, sizeof(built), "a date the loader does not give");
        writeLog("%s is neither The Last of Us Part I nor The Last of Us Part "
                 "II (it was built on %s), so You Can't Stop This does nothing",
                 game, built);
        return 1;
    }
    if (global_placeCount > CANT_STOP_PLACES_MOST) global_placeCount = CANT_STOP_PLACES_MOST;
    for (int r = 0; r < CANT_STOP_HUD_ROWS; ++r)
        global_hudRowId[r] = idOfName(hudRowName[r]);

    if (!findTheGame()) return 1;
    applyGroups();

    if (loaderHookFunction("ScriptManager::ListenerUpdate",
                           listenerUpdateSignature, gameTick, nullptr))
        global_hooksPlaced |= CANT_STOP_HOOK_TICK;
    else if (global_game == CANT_STOP_GAME_PART_TWO)
        writeLog("the loader refused the hook on ScriptManager::ListenerUpdate, "
                 "so No Return's daily run cannot be told apart and "
                 "You Can't Stop This changes nothing");
    else
        writeLog("the loader refused the hook on ScriptManager::ListenerUpdate, "
                 "so a change to the settings takes effect only when the game "
                 "is started again, and %s stays as the game has it",
                 groupWhat[CANT_STOP_GROUP_LISTEN_MODE]);
    return 1;
}

BOOL APIENTRY DllMain(HMODULE self, DWORD reason, LPVOID) {
    if (reason != DLL_PROCESS_ATTACH) return TRUE;
    DisableThreadLibraryCalls(self);

    char folder[MAX_PATH];
    const DWORD length = GetModuleFileNameA(self, folder, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) return TRUE;
    char* slash = strrchr(folder, '\\');
    if (slash) *slash = 0;
    pathsFrom(folder);

    CloseHandle(CreateThread(nullptr, 0, standalone, nullptr, 0, nullptr));
    return TRUE;
}
