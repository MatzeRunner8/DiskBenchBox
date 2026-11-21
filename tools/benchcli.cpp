// Pruefwerkzeug fuer das Messmodul (Konsole): benchcli <Ordner> [MiB] [Sekunden] [Test ...]
// Ohne Testangaben laufen sechs Standardtests lesend und schreibend. Eigene Tests in der Form
// seq:<KiB>:<Q>:<T> oder rnd:<KiB>:<Q>:<T>, optional mit :r oder :w nur fuer eine Richtung.
#include "../src/engine.h"
#include <cstdio>
#include <cstdlib>
#include <vector>

struct T { std::wstring name; bool rnd; uint32_t kb; int q, t; int dir; };   // dir: 0 beide, 1 lesen, 2 schreiben

int wmain(int argc, wchar_t** argv)
{
    if (argc < 2) {
        wprintf(L"benchcli <Ordner> [MiB=256] [Sekunden=3] [seq|rnd:<KiB>:<Q>:<T>[:r|:w] ...]\n");
        return 2;
    }
    uint64_t mib = argc > 2 ? _wtoi(argv[2]) : 256;
    double sec = argc > 3 ? _wtof(argv[3]) : 3;
    std::vector<T> tests;
    for (int i = 4; i < argc; i++) {
        wchar_t kind[8] = {}, dir[4] = {};
        unsigned kb = 0;
        int q = 0, t = 0;
        int n = swscanf_s(argv[i], L"%3[a-z]:%u:%d:%d:%1[rw]", kind, 8, &kb, &q, &t, dir, 4);
        if (n < 4) {
            wprintf(L"Unverstaendlich: %s\n", argv[i]);
            return 2;
        }
        tests.push_back({ argv[i], kind[0] == L'r', kb, q, t, dir[0] == L'r' ? 1 : dir[0] == L'w' ? 2 : 0 });
    }
    if (tests.empty())
        tests = { { L"SEQ1M Q8T1  ", false, 1024, 8, 1, 0 }, { L"SEQ1M Q1T1  ", false, 1024, 1, 1, 0 }, { L"RND4K Q32T1 ", true, 4, 32, 1, 0 },
                  { L"RND4K Q1T1  ", true, 4, 1, 1, 0 },     { L"RND4K Q32T16", true, 4, 32, 16, 0 },   { L"SEQ1M Q4T4  ", false, 1024, 4, 4, 0 } };

    std::atomic<bool> cancel{ false };
    bench::TestFile f;
    DWORD e = f.Create(argv[1], mib << 20, false, cancel, nullptr);
    if (e) {
        wprintf(L"Create fehlgeschlagen: %lu\n", e);
        return 1;
    }
    wprintf(L"Datei: %s (%llu MiB)\n", f.Path().c_str(), mib);
    int rc = 0;
    for (int wr = 0; wr < 2; wr++)
        for (auto& t : tests) {
            if (t.dir == (wr ? 1 : 2)) continue;
            bench::TestSpec sp{ t.rnd, t.kb * 1024, t.q, t.t, wr == 1 };
            bench::TestResult r = bench::RunTest(f.Path(), f.Size(), sp, sec, false, cancel);
            if (r.ok) wprintf(L"%s %-18s %10.2f MB/s %10.0f IOPS %10.1f us\n", wr ? L"W" : L"R", t.name.c_str(), r.mbps, r.iops, r.latencyUs);
            else {
                wprintf(L"%s %-18s FEHLER %lu\n", wr ? L"W" : L"R", t.name.c_str(), r.error);
                rc = 1;
            }
        }
    std::wstring p = f.Path();
    f.Remove();
    wprintf(L"Aufgeraeumt: %s\n", GetFileAttributesW(p.c_str()) == INVALID_FILE_ATTRIBUTES ? L"ja" : L"NEIN");
    return rc;
}
