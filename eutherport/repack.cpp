// Rebuild a single installed file from a verified WoL enUS DVD archive.
// The caller supplies the destination from retail-files.txt, never from the disc.
#include <StormLib.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

using std::string;

static void check(bool ok, const string &name) {
    if (!ok) {
        fprintf(stderr, "Archive error %u: %s\n", unsigned(SErrGetLastError()), name.c_str());
        exit(1);
    }
}

static std::vector<char> readEntry(HANDLE archive, const string &path) {
    HANDLE input;
    check(SFileOpenFileEx(archive, path.c_str(), SFILE_OPEN_FROM_MPQ, &input), path);
    DWORD size = SFileGetFileSize(input, nullptr), count = 0;
    check(size < 512u * 1024 * 1024, path);
    std::vector<char> data(size);
    check(!size || (SFileReadFile(input, data.data(), size, &count, nullptr) && count == size), path);
    check(SFileCloseFile(input), path);
    return data;
}

int main(int argc, char **argv) {
    if (argc != 4) return 2;
    // A worker owns one mounted disc for its entire lifetime.
    static HANDLE disc = nullptr;
    if (!disc) check(SFileOpenArchive(argv[1], 0, MPQ_OPEN_READ_ONLY | STREAM_PROVIDER_MPQE |
                           MPQ_OPEN_NO_ATTRIBUTES, &disc), "Installer Tome");
    string name = argv[2];
    if (name.rfind("Support/", 0) == 0 || name.rfind("Versions/", 0) == 0 ||
        name == "Mods/Core.SC2Mod/Index.SC2Locale") {
        std::replace(name.begin(), name.end(), '/', '\\');
        auto bytes = readEntry(disc, (name.find("Index.SC2Locale") == string::npos ?
                                      "fileset.IX86\\" : "fileset.base\\") + name);
        FILE *file = fopen(argv[3], "wb");
        check(file && fwrite(bytes.data(), 1, bytes.size(), file) == bytes.size() && !fclose(file), name);
    } else {
        std::replace(name.begin(), name.end(), '/', '#');
        string prefix = "Repack-MPQ\\fileset.";
        prefix += name.find("#enUS.") == string::npos ? "base#" : "enUS#";
        prefix += name + "\\";
        std::vector<string> entries;
        SFILE_FIND_DATA entry;
        HANDLE search = SFileFindFirstFile(disc, "*", &entry, nullptr);
        check(search != nullptr, name);
        do {
            string path(entry.cFileName);
            if (path.rfind(prefix, 0) == 0) entries.push_back(path.substr(prefix.size()));
        } while (SFileFindNextFile(search, &entry));
        SFileFindClose(search);
        check(!entries.empty(), name);
        HANDLE output;
        check(SFileCreateArchive(argv[3], MPQ_CREATE_ARCHIVE_V2 | MPQ_CREATE_LISTFILE |
                                 MPQ_CREATE_ATTRIBUTES, entries.size() * 4 + 30, &output), name);
        unsigned done = 0;
        for (const string &path : entries) {
            auto bytes = readEntry(disc, prefix + path);
            HANDLE file;
            check(SFileCreateFile(output, path.c_str(), 0, bytes.size(), 0, MPQ_FILE_COMPRESS, &file), path);
            check(bytes.empty() || SFileWriteFile(file, bytes.data(), bytes.size(), MPQ_COMPRESSION_ZLIB), path);
            check(SFileFinishFile(file), path);
            if (++done % 500 == 0) {
                printf("%s %u/%zu\n", argv[2], done, entries.size());
                fflush(stdout);
            }
        }
        check(SFileCloseArchive(output), name);
    }
#ifndef __EMSCRIPTEN__
    check(SFileCloseArchive(disc), name);
#endif
}
