// DiskBenchBox - Messmodul
#include "engine.h"
#include <winioctl.h>
#include <vector>

namespace bench {

namespace {

struct Rng {
    uint64_t s;
    uint64_t next()
    {
        s ^= s >> 12;
        s ^= s << 25;
        s ^= s >> 27;
        return s * 0x2545F4914F6CDD1DULL;
    }
};

LONGLONG Qpc()
{
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return t.QuadPart;
}

LONGLONG QpcFreq()
{
    LARGE_INTEGER t;
    QueryPerformanceFrequency(&t);
    return t.QuadPart;
}

uint64_t Seed()
{
    return ((uint64_t)Qpc() ^ ((uint64_t)GetCurrentThreadId() << 32) ^ 0x9E3779B97F4A7C15ULL) | 1;
}

void FillRandom(void* p, size_t bytes, Rng& r)
{
    uint64_t* q = (uint64_t*)p;
    for (size_t i = 0, n = bytes / 8; i < n; i++) q[i] = r.next();
}

constexpr DWORD kShareAll = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;

// ----------------------------------------------------------------------- ein Test

struct Shared {
    const std::wstring* path = nullptr;
    TestSpec spec;
    uint64_t blocks = 0;
    bool zero = false;
    HANDLE startEvent = nullptr;
    std::atomic<int> ready{ 0 };
    std::atomic<bool> stop{ false };
    std::atomic<uint64_t> seq{ 0 };    // gemeinsamer Zeiger fuer fortlaufende Zugriffe
    LONGLONG tEnd = 0;
};

struct Worker {
    Shared* sh = nullptr;
    HANDLE thread = nullptr;
    uint64_t bytes = 0, ios = 0;
    double latTicks = 0;
    DWORD error = 0;
};

struct Io {
    OVERLAPPED ov;      // muss das erste Feld bleiben
    BYTE* buf;
    LONGLONG t0;
};

DWORD WINAPI WorkerProc(void* param)
{
    Worker& w = *(Worker*)param;
    Shared& sh = *w.sh;
    const TestSpec& sp = sh.spec;
    Rng rng{ Seed() };
    std::vector<Io> ios((size_t)sp.queues);
    BYTE* mem = nullptr;
    HANDLE port = nullptr;

    HANDLE h = CreateFileW(sh.path->c_str(), sp.write ? GENERIC_WRITE : GENERIC_READ, kShareAll, nullptr, OPEN_EXISTING,
        FILE_FLAG_NO_BUFFERING | FILE_FLAG_OVERLAPPED | (sp.random ? FILE_FLAG_RANDOM_ACCESS : FILE_FLAG_SEQUENTIAL_SCAN), nullptr);
    if (h == INVALID_HANDLE_VALUE) w.error = GetLastError();
    if (!w.error) {
        port = CreateIoCompletionPort(h, nullptr, 0, 1);
        if (!port) w.error = GetLastError();
    }
    if (!w.error) {
        SIZE_T total = (SIZE_T)sp.blockBytes * (SIZE_T)sp.queues;
        mem = (BYTE*)VirtualAlloc(nullptr, total, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (!mem) w.error = GetLastError();
        else {
            if (sp.write && !sh.zero) FillRandom(mem, total, rng);
            else SecureZeroMemory(mem, total);      // Seiten vor der Messung wirklich belegen
            for (int i = 0; i < sp.queues; i++) ios[(size_t)i].buf = mem + (SIZE_T)i * sp.blockBytes;
        }
    }

    sh.ready.fetch_add(1);
    WaitForSingleObject(sh.startEvent, INFINITE);

    if (!w.error && !sh.stop.load()) {
        int pending = 0;
        bool cancelled = false;
        auto issue = [&](Io& io) {
            uint64_t idx = (sp.random ? rng.next() : sh.seq.fetch_add(1)) % sh.blocks;
            uint64_t off = idx * sp.blockBytes;
            io.ov = {};
            io.ov.Offset = (DWORD)off;
            io.ov.OffsetHigh = (DWORD)(off >> 32);
            io.t0 = Qpc();
            BOOL ok = sp.write ? WriteFile(h, io.buf, sp.blockBytes, nullptr, &io.ov) : ReadFile(h, io.buf, sp.blockBytes, nullptr, &io.ov);
            if (!ok && GetLastError() != ERROR_IO_PENDING) {
                if (!w.error) w.error = GetLastError();
                sh.stop.store(true);
                return;
            }
            pending++;      // auch bei sofortigem Erfolg kommt eine Meldung ueber den Port
        };
        for (auto& io : ios) {
            if (sh.stop.load()) break;
            issue(io);
        }
        while (pending > 0) {
            DWORD n = 0;
            ULONG_PTR key = 0;
            OVERLAPPED* pov = nullptr;
            BOOL ok = GetQueuedCompletionStatus(port, &n, &key, &pov, 50);
            DWORD err = ok ? 0 : GetLastError();
            LONGLONG now = Qpc();
            bool over = sh.stop.load() || now >= sh.tEnd;
            if (!pov) {
                if (err != WAIT_TIMEOUT) {      // Port selbst gestoert
                    if (!w.error) w.error = err;
                    sh.stop.store(true);
                    break;
                }
                if (over && !cancelled) {
                    CancelIoEx(h, nullptr);
                    cancelled = true;
                }
                continue;
            }
            pending--;
            Io& io = *(Io*)pov;
            if (ok) {
                if (!over) {
                    w.bytes += n;
                    w.ios++;
                    w.latTicks += (double)(now - io.t0);
                }
            } else if (err != ERROR_OPERATION_ABORTED) {
                if (!w.error) w.error = err;
                sh.stop.store(true);
                over = true;
            }
            if (!over) issue(io);
            else if (!cancelled) {
                CancelIoEx(h, nullptr);
                cancelled = true;
            }
        }
    }

    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    if (port) CloseHandle(port);
    if (mem) VirtualFree(mem, 0, MEM_RELEASE);
    return 0;
}

} // namespace

// ======================================================================= Testdatei

DWORD TestFile::Create(const std::wstring& dir, uint64_t sizeBytes, bool zeroData, const std::atomic<bool>& cancel,
                       const std::function<void(int)>& progress)
{
    Remove();
    constexpr DWORD kChunk = 1u << 20;
    if (dir.empty() || sizeBytes < kChunk || sizeBytes % kChunk) return ERROR_INVALID_PARAMETER;

    std::wstring base = dir;
    if (base.back() != L'\\' && base.back() != L'/') base += L'\\';
    wchar_t name[40];
    swprintf_s(name, L"DiskBenchBox-%08X", (unsigned)(GetTickCount() ^ (GetCurrentProcessId() * 2654435761u)));
    folder_ = base + name;
    if (!CreateDirectoryW(folder_.c_str(), nullptr)) {
        DWORD e = GetLastError();
        folder_.clear();
        return e;
    }
    path_ = folder_ + L"\\bench.tmp";
    keeper_ = CreateFileW(path_.c_str(), GENERIC_READ | GENERIC_WRITE | DELETE, kShareAll, nullptr, CREATE_ALWAYS,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_NO_BUFFERING | FILE_FLAG_SEQUENTIAL_SCAN | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (keeper_ == INVALID_HANDLE_VALUE) {
        DWORD e = GetLastError();
        Remove();
        return e;
    }

    // Komprimierung des Dateisystems fuer diese Datei abschalten (sonst misst man den Komprimierer)
    USHORT fmt = COMPRESSION_FORMAT_NONE;
    DWORD ret = 0;
    DeviceIoControl(keeper_, FSCTL_SET_COMPRESSION, &fmt, sizeof fmt, nullptr, 0, &ret, nullptr);

    DWORD err = 0;
    LARGE_INTEGER li;
    li.QuadPart = (LONGLONG)sizeBytes;
    if (!SetFilePointerEx(keeper_, li, nullptr, FILE_BEGIN) || !SetEndOfFile(keeper_)) err = GetLastError();
    li.QuadPart = 0;
    if (!err && !SetFilePointerEx(keeper_, li, nullptr, FILE_BEGIN)) err = GetLastError();

    BYTE* buf = nullptr;
    if (!err) {
        buf = (BYTE*)VirtualAlloc(nullptr, kChunk, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (!buf) err = GetLastError();
    }
    if (!err) {
        Rng rng{ Seed() };
        uint64_t chunks = sizeBytes / kChunk;
        for (uint64_t i = 0; i < chunks; i++) {
            if (cancel.load()) {
                err = ERROR_CANCELLED;
                break;
            }
            if (!zeroData) FillRandom(buf, kChunk, rng);    // jeder Block anders: Deduplizierung greift nicht
            DWORD wr = 0;
            if (!WriteFile(keeper_, buf, kChunk, &wr, nullptr) || wr != kChunk) {
                err = GetLastError();
                if (!err) err = ERROR_DISK_FULL;
                break;
            }
            if (progress) progress((int)((i + 1) * 100 / chunks));
        }
    }
    if (buf) VirtualFree(buf, 0, MEM_RELEASE);
    if (!err && !FlushFileBuffers(keeper_)) {
        DWORD e = GetLastError();
        if (e != ERROR_INVALID_FUNCTION && e != ERROR_NOT_SUPPORTED) err = e;
    }
    if (err) {
        Remove();
        return err;
    }
    size_ = sizeBytes;
    return 0;
}

void TestFile::Remove()
{
    if (keeper_ != INVALID_HANDLE_VALUE) {
        CloseHandle(keeper_);       // loescht die Datei
        keeper_ = INVALID_HANDLE_VALUE;
    }
    if (!path_.empty()) DeleteFileW(path_.c_str());     // falls das Dateisystem DELETE_ON_CLOSE nicht kennt
    if (!folder_.empty()) RemoveDirectoryW(folder_.c_str());
    path_.clear();
    folder_.clear();
    size_ = 0;
}

// ======================================================================= Test fahren

TestResult RunTest(const std::wstring& path, uint64_t fileSize, const TestSpec& spec, double seconds, bool zeroData,
                   const std::atomic<bool>& cancel)
{
    TestResult r;
    if (spec.blockBytes == 0 || spec.blockBytes % 4096 || spec.queues < 1 || spec.queues > 1024 || spec.threads < 1 ||
        spec.threads > MAXIMUM_WAIT_OBJECTS || seconds <= 0 || fileSize / spec.blockBytes == 0) {
        r.error = ERROR_INVALID_PARAMETER;
        return r;
    }
    Shared sh;
    sh.path = &path;
    sh.spec = spec;
    sh.blocks = fileSize / spec.blockBytes;
    sh.zero = zeroData;
    sh.startEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!sh.startEvent) {
        r.error = GetLastError();
        return r;
    }

    std::vector<Worker> ws((size_t)spec.threads);
    std::vector<HANDLE> handles;
    DWORD startErr = 0;
    for (auto& w : ws) {
        w.sh = &sh;
        w.thread = CreateThread(nullptr, 0, WorkerProc, &w, 0, nullptr);
        if (!w.thread) {
            startErr = GetLastError();
            break;
        }
        handles.push_back(w.thread);
    }
    while (sh.ready.load() < (int)handles.size()) Sleep(1);
    if (startErr) sh.stop.store(true);
    sh.tEnd = Qpc() + (LONGLONG)(seconds * (double)QpcFreq());
    SetEvent(sh.startEvent);

    while (!handles.empty() && WaitForMultipleObjects((DWORD)handles.size(), handles.data(), TRUE, 50) == WAIT_TIMEOUT)
        if (cancel.load()) sh.stop.store(true);

    uint64_t bytes = 0, ios = 0;
    double lat = 0;
    DWORD err = startErr;
    for (auto& w : ws) {
        if (w.thread) CloseHandle(w.thread);
        bytes += w.bytes;
        ios += w.ios;
        lat += w.latTicks;
        if (!err) err = w.error;
    }
    CloseHandle(sh.startEvent);

    if (cancel.load()) err = ERROR_CANCELLED;
    if (err) {
        r.error = err;
        return r;
    }
    r.ok = true;
    r.mbps = (double)bytes / seconds / 1e6;
    r.iops = (double)ios / seconds;
    r.latencyUs = ios ? lat / (double)ios * 1e6 / (double)QpcFreq() : 0;
    return r;
}

} // namespace bench
