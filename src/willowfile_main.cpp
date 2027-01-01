// A small command line program to try the file code before there is a window.
#include <chrono>
#include <cstdio>
#include <filesystem>

#include "willow_file.h"

using namespace willow;

static int run(const std::filesystem::path& in, const std::filesystem::path* out) {
    auto start = std::chrono::steady_clock::now();
    auto seconds = [&] {
        auto now = std::chrono::steady_clock::now();
        double s = std::chrono::duration<double>(now - start).count();
        start = now;
        return s;
    };
    ReadResult r;
    std::string error = loadFile(in, r);
    if (!error.empty()) return std::fprintf(stderr, "Could not open the file: %s\n", error.c_str()), 1;
    std::printf("%u items read in %.3f s\n", r.outline.count(), seconds());
    for (const Notice& n : r.notices) {
        std::printf("  %s (%llu", n.what.c_str(), (unsigned long long)n.count);
        if (n.line) std::printf(", first at line %llu", (unsigned long long)n.line);
        std::printf(")\n");
    }
    if (!out) return 0;
    Format format = out->extension() == ".willow" ? Format::Willow : Format::Opml;
    seconds();
    error = saveFile(r.outline, *out, format);
    if (!error.empty()) return std::fprintf(stderr, "Could not save the file: %s\n", error.c_str()), 1;
    std::printf("Saved as %s in %.3f s\n", format == Format::Willow ? ".willow" : "OPML", seconds());
    return 0;
}

static int usage() {
    std::puts("willowfile input [output]\n\n"
              "Reads a .willow, .opml or .xml file and lists what was not recognised.\n"
              "With an output name it also saves: .willow keeps everything, any other\n"
              "extension is an OPML export.");
    return 2;
}

#ifdef _WIN32
#include <windows.h>
int wmain(int argc, wchar_t** argv) {
    SetConsoleOutputCP(CP_UTF8);
#else
int main(int argc, char** argv) {
#endif
    if (argc < 2 || argc > 3) return usage();
    std::filesystem::path in = argv[1], out;
    if (argc == 3) out = argv[2];
    return run(in, argc == 3 ? &out : nullptr);
}
