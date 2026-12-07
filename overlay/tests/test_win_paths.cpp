/*
    Headless tests for the Windows path helpers and directory enumeration used
    by the folder chooser. No window, theme or GPU is required.
*/

#include "../include/WinPath.hpp"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#endif

namespace {

int g_failures = 0;

void check(bool condition, const char *expression, const char *file, int line) {
    if(condition)
        return;
    std::fprintf(stderr, "FAIL %s:%d: %s\n", file, line, expression);
    ++g_failures;
}

void check_eq_string(const std::string &actual, const std::string &expected, const char *expression, const char *file, int line) {
    if(actual == expected)
        return;
    std::fprintf(stderr, "FAIL %s:%d: %s\n  expected: \"%s\"\n  actual:   \"%s\"\n",
        file, line, expression, expected.c_str(), actual.c_str());
    ++g_failures;
}

#define CHECK(expr) check((expr), #expr, __FILE__, __LINE__)
#define CHECK_EQ(actual, expected) check_eq_string((actual), (expected), #actual, __FILE__, __LINE__)

using gsr::winpath::normalize;
using gsr::winpath::join;
using gsr::winpath::parent;
using gsr::winpath::root;

void test_normalize() {
    CHECK_EQ(normalize(""), "");
    CHECK_EQ(normalize("This PC"), "This PC");
    CHECK_EQ(normalize("PC"), "PC");
    CHECK_EQ(normalize("C:"), "C:\\");
    CHECK_EQ(normalize("C:\\"), "C:\\");
    CHECK_EQ(normalize("C:/"), "C:\\");
    CHECK_EQ(normalize("C:\\Windows\\"), "C:\\Windows");
    CHECK_EQ(normalize("C:/Windows/System32/"), "C:\\Windows\\System32");
    CHECK_EQ(normalize("C:\\Windows\\\\System32"), "C:\\Windows\\System32");
    CHECK_EQ(normalize("C:\\Windows\\.\\System32"), "C:\\Windows\\System32");
    CHECK_EQ(normalize("C:\\Windows\\.."), "C:\\");
    CHECK_EQ(normalize("C:\\Windows\\System32\\..\\.."), "C:\\");
    CHECK_EQ(normalize("."), ".");
    CHECK_EQ(normalize(".."), "..");
    CHECK_EQ(normalize("foo\\bar\\..\\baz"), "foo\\baz");
    CHECK_EQ(normalize("\\\\server\\share"), "\\\\server\\share\\");
    CHECK_EQ(normalize("\\\\server\\share\\"), "\\\\server\\share\\");
    CHECK_EQ(normalize("\\\\server\\share\\folder\\"), "\\\\server\\share\\folder");
    CHECK_EQ(normalize("\\\\server\\share\\\\folder\\.\\sub\\.."), "\\\\server\\share\\folder");
}

void test_join() {
    CHECK_EQ(join("C:\\", "Users"), "C:\\Users");
    CHECK_EQ(join("C:\\Users\\", "sebas"), "C:\\Users\\sebas");
    CHECK_EQ(join("C:\\Users\\sebas", "..\\Public"), "C:\\Users\\Public");
    CHECK_EQ(join("C:/Users/sebas", "Videos"), "C:\\Users\\sebas\\Videos");
    CHECK_EQ(join("C:\\Users", "D:\\Games"), "D:\\Games");
    CHECK_EQ(join("C:\\Users", "\\\\server\\share\\folder"), "\\\\server\\share\\folder");
    CHECK_EQ(join("\\\\server\\share", "folder"), "\\\\server\\share\\folder");
    CHECK_EQ(join("\\\\server\\share\\", "folder"), "\\\\server\\share\\folder");
    CHECK_EQ(join("This PC", "C:/"), "C:\\");
    CHECK_EQ(join("", "C:/"), "C:\\");
    CHECK_EQ(join("C:\\Users", ""), "C:\\Users");
    CHECK_EQ(join("C:\\Program Files", "Souris GSR"), "C:\\Program Files\\Souris GSR");
}

void test_root_and_parent() {
    CHECK_EQ(root("C:\\Users"), "C:\\");
    CHECK_EQ(root("C:/Users"), "C:\\");
    CHECK_EQ(root("C:\\"), "C:\\");
    CHECK_EQ(root("\\\\server\\share\\folder"), "\\\\server\\share\\");
    CHECK_EQ(root("\\\\server\\share"), "\\\\server\\share\\");
    CHECK_EQ(root("relative\\path"), "");
    CHECK_EQ(root("C:foo"), "C:");

    CHECK_EQ(parent("C:\\"), "");
    CHECK_EQ(parent("C:/"), "");
    CHECK_EQ(parent("C:\\Users"), "C:\\");
    CHECK_EQ(parent("C:\\Users\\sebas"), "C:\\Users");
    CHECK_EQ(parent("C:\\Users\\sebas\\"), "C:\\Users");
    CHECK_EQ(parent("\\\\server\\share"), "");
    CHECK_EQ(parent("\\\\server\\share\\"), "");
    CHECK_EQ(parent("\\\\server\\share\\folder"), "\\\\server\\share\\");
    CHECK_EQ(parent("\\\\server\\share\\folder\\sub"), "\\\\server\\share\\folder");
    CHECK_EQ(parent("foo\\bar"), "foo");
    CHECK_EQ(parent("foo"), ".");
    CHECK_EQ(parent("."), ".");
    CHECK_EQ(parent(""), "");
    CHECK_EQ(parent("C:foo"), "C:");
}

void test_predicates_and_case() {
    CHECK(gsr::winpath::is_virtual_directory(""));
    CHECK(gsr::winpath::is_virtual_directory("This PC"));
    CHECK(gsr::winpath::is_virtual_directory("Drives"));
    CHECK(gsr::winpath::is_virtual_directory("PC"));
    CHECK(!gsr::winpath::is_virtual_directory("C:\\"));

    CHECK(gsr::winpath::is_unc_path("\\\\server\\share"));
    CHECK(!gsr::winpath::is_unc_path("C:\\"));
    CHECK(gsr::winpath::is_drive_root("C:"));
    CHECK(gsr::winpath::is_drive_root("C:\\"));
    CHECK(gsr::winpath::is_drive_root("C:/"));
    CHECK(!gsr::winpath::is_drive_root("C:\\Users"));
    CHECK(gsr::winpath::is_absolute("C:\\Users"));
    CHECK(gsr::winpath::is_absolute("\\\\server\\share"));
    CHECK(!gsr::winpath::is_absolute("Users"));

    CHECK(gsr::winpath::equals_ignore_case("C:\\Temp", "c:\\temp"));
    CHECK(gsr::winpath::equals_ignore_case("\\\\SERVER\\Share", "\\\\server\\share"));
    CHECK(!gsr::winpath::equals_ignore_case("C:\\Temp", "C:\\Tmp"));
    CHECK_EQ(gsr::winpath::casefold("C:\\Temp\\Mixed"), "c:\\temp\\mixed");
}

void test_unicode_and_long_paths() {
    const std::string unicode_child = u8"Jos\u00E9 \u89C6\u9891";
    const std::string unicode = u8"C:\\Users\\Jos\u00E9 \u89C6\u9891";
    CHECK_EQ(normalize(unicode), unicode);
    CHECK_EQ(join("C:\\Users", unicode_child), unicode);

    const std::wstring wide = gsr::winpath::utf8_to_wide(unicode);
    CHECK(!wide.empty());
    CHECK_EQ(gsr::winpath::wide_to_utf8(wide), unicode);

    std::string long_path = "C:\\";
    for(int i = 0; i < 40; ++i)
        long_path += "abcdefghij\\";
    long_path += "final";
    CHECK(long_path.size() > 260);
    CHECK_EQ(normalize(long_path), long_path);
    CHECK_EQ(root(long_path), "C:\\");
    CHECK_EQ(gsr::winpath::wide_to_utf8(gsr::winpath::utf8_to_wide(long_path)), long_path);
}

#ifdef _WIN32
std::string path_to_utf8(const std::filesystem::path &path) {
    return gsr::winpath::wide_to_utf8(path.wstring());
}

bool contains_name(const std::vector<gsr::winpath::DirectoryEntry> &entries, const std::string &name) {
    for(const gsr::winpath::DirectoryEntry &entry : entries) {
        if(entry.name == name)
            return true;
    }
    return false;
}

std::filesystem::path make_temp_root() {
    wchar_t buffer[MAX_PATH]{};
    const DWORD length = GetTempPathW(MAX_PATH, buffer);
    std::filesystem::path root = (length > 0 && length < MAX_PATH) ? std::filesystem::path(buffer) : std::filesystem::path(L".");
    root /= L"sgsr-path-test-" + std::to_wstring(GetCurrentProcessId());
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    std::filesystem::create_directories(root, ec);
    return root;
}

void test_directory_listing() {
    const std::filesystem::path root_path = make_temp_root();
    std::error_code ec;
    if(ec || !std::filesystem::is_directory(root_path, ec)) {
        std::fprintf(stderr, "FAIL: could not create temp directory for listing test\n");
        ++g_failures;
        return;
    }

    const std::filesystem::path visible = root_path / L"Visible Dir";
    const std::filesystem::path hidden = root_path / L"HiddenDir";
    const std::filesystem::path unicode = root_path / L"Espa\u00F1ol \u89C6\u9891";
    const std::filesystem::path file = root_path / L"not-a-directory.txt";

    std::filesystem::create_directories(visible, ec);
    std::filesystem::create_directories(hidden, ec);
    std::filesystem::create_directories(unicode, ec);
    {
        std::FILE *f = std::fopen(path_to_utf8(file).c_str(), "wb");
        if(f) {
            const char data[] = "test";
            std::fwrite(data, 1, sizeof(data) - 1, f);
            std::fclose(f);
        }
    }

    SetFileAttributesW(hidden.wstring().c_str(), FILE_ATTRIBUTE_HIDDEN);
    const DWORD hidden_attributes = GetFileAttributesW(hidden.wstring().c_str());
    CHECK(hidden_attributes != INVALID_FILE_ATTRIBUTES && (hidden_attributes & FILE_ATTRIBUTE_HIDDEN));

    std::vector<gsr::winpath::DirectoryEntry> entries;
    std::string error;
    const gsr::winpath::ListDirectoryResult result = gsr::winpath::list_subdirectories(path_to_utf8(root_path), entries, error);
    CHECK(result == gsr::winpath::ListDirectoryResult::Ok);
    CHECK(error.empty());
    CHECK(contains_name(entries, "Visible Dir"));
    CHECK(contains_name(entries, "HiddenDir"));
    CHECK(contains_name(entries, u8"Espa\u00F1ol \u89C6\u9891"));
    CHECK(!contains_name(entries, "not-a-directory.txt"));

    // Deterministic ordering.
    bool sorted = true;
    for(size_t i = 1; i < entries.size(); ++i) {
        if(gsr::winpath::compare_ignore_case(entries[i - 1].name, entries[i].name) > 0)
            sorted = false;
    }
    CHECK(sorted);

    // Missing and non-directory paths report an error instead of throwing.
    entries.clear();
    error.clear();
    CHECK(gsr::winpath::list_subdirectories(path_to_utf8(root_path / L"missing"), entries, error) == gsr::winpath::ListDirectoryResult::NotFound);
    CHECK(!error.empty());
    entries.clear();
    error.clear();
    CHECK(gsr::winpath::list_subdirectories(path_to_utf8(file), entries, error) == gsr::winpath::ListDirectoryResult::NotADirectory);
    CHECK(!error.empty());

    // A protected system directory may be accessible when the tests run as
    // administrator; either way enumeration must fail gracefully.
    entries.clear();
    error.clear();
    const gsr::winpath::ListDirectoryResult protected_result = gsr::winpath::list_subdirectories("C:\\System Volume Information", entries, error);
    CHECK(protected_result == gsr::winpath::ListDirectoryResult::PermissionDenied ||
        protected_result == gsr::winpath::ListDirectoryResult::Ok ||
        protected_result == gsr::winpath::ListDirectoryResult::NotFound);

    // "This PC" is virtual and never enumerated as a filesystem path.
    entries.clear();
    error.clear();
    CHECK(gsr::winpath::list_subdirectories("This PC", entries, error) == gsr::winpath::ListDirectoryResult::VirtualRoot);
    CHECK(entries.empty());

    std::filesystem::remove_all(root_path, ec);
}
#endif

} // namespace

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    std::printf("=== Windows path handling tests ===\n");

    test_normalize();
    test_join();
    test_root_and_parent();
    test_predicates_and_case();
    test_unicode_and_long_paths();
#ifdef _WIN32
    test_directory_listing();
#endif

    if(g_failures != 0) {
        std::fprintf(stderr, "=== %d path test(s) FAILED ===\n", g_failures);
        return 1;
    }

    std::printf("=== All Windows path tests passed ===\n");
    return 0;
}
