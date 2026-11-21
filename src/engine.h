#pragma once
// DiskBenchBox - Messmodul: Testdatei anlegen und ungepufferte Lese-/Schreibtests fahren.
//
// Jeder Test laeuft mit T Threads, jeder Thread haelt Q Auftraege gleichzeitig offen
// (ueberlappte Ein-/Ausgabe ueber einen Completion Port). Der Windows-Cache ist abgeschaltet
// (FILE_FLAG_NO_BUFFERING), gemessen wird also der Datentraeger und nicht der Arbeitsspeicher.
#include <windows.h>
#include <atomic>
#include <cstdint>
#include <functional>
#include <string>

namespace bench {

struct TestSpec {
    bool random = false;        // wahlfreie statt fortlaufender Zugriffe
    uint32_t blockBytes = 0;    // Vielfaches von 4096
    int queues = 1;             // gleichzeitige Auftraege je Thread
    int threads = 1;            // hoechstens 64
    bool write = false;
};

struct TestResult {
    bool ok = false;
    DWORD error = 0;            // Windows-Fehlercode, ERROR_CANCELLED bei Abbruch
    double mbps = 0;            // 1 MB = 1.000.000 Bytes
    double iops = 0;
    double latencyUs = 0;       // mittlere Antwortzeit je Auftrag
};

class TestFile {
public:
    TestFile() = default;
    TestFile(const TestFile&) = delete;
    TestFile& operator=(const TestFile&) = delete;
    ~TestFile() { Remove(); }

    // Legt <dir>\DiskBenchBox-XXXXXXXX\bench.tmp an und fuellt sie (Zufallsdaten oder Nullen).
    // Rueckgabe 0 oder Windows-Fehlercode. Die Datei verschwindet auch bei einem Absturz
    // des Programms wieder (FILE_FLAG_DELETE_ON_CLOSE).
    DWORD Create(const std::wstring& dir, uint64_t sizeBytes, bool zeroData, const std::atomic<bool>& cancel,
                 const std::function<void(int percent)>& progress);
    void Remove();

    const std::wstring& Path() const { return path_; }
    uint64_t Size() const { return size_; }

private:
    HANDLE keeper_ = INVALID_HANDLE_VALUE;
    std::wstring folder_, path_;
    uint64_t size_ = 0;
};

TestResult RunTest(const std::wstring& path, uint64_t fileSize, const TestSpec& spec, double seconds, bool zeroData,
                   const std::atomic<bool>& cancel);

} // namespace bench
