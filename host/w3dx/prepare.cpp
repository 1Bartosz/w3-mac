// The engine's fixed pipelines, made before the game asks for them. The game makes many on its render thread the
// first time an effect is on the screen, and with nothing compiled that stops the picture: the water's seven take
// about half a second. They are known ahead: the shaders are in the user's own
// staticshaderDx12_0.cache and exe, and pipelines.inc names them by digest with the state they are used in.
//
// The root signatures are the game's: when it makes one that the list knows, a background thread makes that
// signature's pipelines on the same device and keeps them. Mullion then has the converted shaders and Metal the
// compiled ones, and the game's own creation of the same pipeline finds both. A pipeline that no longer fits (other
// game files, another version) is only not found by the game, which makes its own as before.
#include "d3d.hpp"
#undef interface
#include "../off.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <mutex>
#include <pthread.h>
#include <string>
#include <string_view>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <unordered_map>
#include <vector>

extern "C" void w3win_game_files(const char **folder, const char **exe);

namespace {
// tools/pipelines.py writes it, and says what a line is
const char *const lines[] = {
#include "pipelines.inc"
};
constexpr size_t WORDS = sizeof(D3D12_GRAPHICS_PIPELINE_STATE_DESC) / 4;
static_assert(WORDS == 164 && offsetof(D3D12_GRAPHICS_PIPELINE_STATE_DESC, BlendState) == 120);  // as in the records

u_int64_t fnv(const void *p, size_t n) {
    u_int64_t h = 0xcbf29ce484222325;
    for (size_t i = 0; i < n; i++) h = (h ^ ((const unsigned char *)p)[i]) * 0x100000001b3;
    return h;
}

// ---- the shaders: every DXBC container of the two files, by the digest it carries
std::unordered_map<std::string_view, D3D12_SHADER_BYTECODE> &shaders = *new std::unordered_map<std::string_view, D3D12_SHADER_BYTECODE>;

bool index_file(const char *path) {
    int f = open(path, O_RDONLY | O_CLOEXEC);
    struct stat s;
    if (f < 0) return false;
    void *m = fstat(f, &s) || !s.st_size ? MAP_FAILED : mmap(0, s.st_size, PROT_READ, MAP_PRIVATE, f, 0);
    close(f);
    if (m == MAP_FAILED) return false;
    const char *b = (const char *)m, *end = b + s.st_size;  // stays mapped: the bytecode is used from there
    for (const char *p = b; end - p >= 32 && (p = (const char *)memmem(p, end - p, "DXBC", 4)); p += 4) {
        u_int32_t size = 0;
        if (end - p >= 32) memcpy(&size, p + 24, 4);
        if (size > 32 && size <= (size_t)(end - p)) shaders.try_emplace({p + 4, 16}, D3D12_SHADER_BYTECODE{p, size});
    }
    return true;
}

bool shader(const char *hex, D3D12_SHADER_BYTECODE &out) {
    if (!strcmp(hex, "-")) return true;
    char digest[16];
    if (strlen(hex) != 32) return false;
    for (int i = 0; i < 16; i++) {
        unsigned v;
        if (sscanf(hex + 2 * i, "%2x", &v) != 1) return false;
        digest[i] = (char)v;
    }
    auto it = shaders.find({digest, 16});
    if (it == shaders.end()) return false;
    out = it->second;
    return true;
}

// ---- a line of the list
std::vector<std::string> words_of(const char *line) {
    std::vector<std::string> w;
    for (const char *p = line; *p;) {
        size_t n = strcspn(p, " ");
        if (n) w.emplace_back(p, n);
        p += n + strspn(p + n, " ");
    }
    return w;
}
void states(const std::vector<std::string> &w, size_t &i, u_int32_t *desc) {
    unsigned at, value;
    for (; i < w.size() && sscanf(w[i].c_str(), "%u:%x", &at, &value) == 2; i++)
        if (at < WORDS) desc[at] = value;
}

bool make(ID3D12Device *device, ID3D12RootSignature *signature, const std::vector<std::string> &w, const u_int32_t *common) {
    ID3D12PipelineState *made = nullptr;  // never released: what it holds is what the game's own is made of
    if (w[0] == "c") {
        D3D12_COMPUTE_PIPELINE_STATE_DESC d{.pRootSignature = signature};
        if (w.size() != 3 || !shader(w[2].c_str(), d.CS) || !d.CS.pShaderBytecode) return false;
        own_shader(d.CS);  // the game's pipeline will have it too
        return device->CreateComputePipelineState(&d, __uuidof(ID3D12PipelineState), (void **)&made) >= 0;
    }
    if (w.size() < 7) return false;
    D3D12_GRAPHICS_PIPELINE_STATE_DESC d;
    memcpy((void *)&d, common, sizeof d);
    size_t i = 7;
    states(w, i, (u_int32_t *)&d);
    d.pRootSignature = signature;
    D3D12_SHADER_BYTECODE *stage[] = {&d.VS, &d.PS, &d.DS, &d.HS, &d.GS};
    for (int k = 0; k < 5; k++) if (!shader(w[2 + k].c_str(), *stage[k])) return false;
    std::vector<D3D12_INPUT_ELEMENT_DESC> in;
    for (; i + 7 <= w.size(); i += 7) {
        auto n = [&](int k) { return (UINT)strtoul(w[i + k].c_str(), 0, 10); };
        in.push_back({w[i].c_str(), n(1), (DXGI_FORMAT)n(2), n(3), n(4), (D3D12_INPUT_CLASSIFICATION)n(5), n(6)});
    }
    if (i != w.size()) return false;
    d.InputLayout = {in.data(), (UINT)in.size()};
    return device->CreateGraphicsPipelineState(&d, __uuidof(ID3D12PipelineState), (void **)&made) >= 0;
}

struct Job { ID3D12Device *device; ID3D12RootSignature *signature; char name[17]; };

void *work(void *p) {
    Job *j = (Job *)p;
    pthread_setname_np("w3dx: pipelines");
    static std::once_flag once;
    static bool found;
    std::call_once(once, [] {
        const char *folder, *exe;
        w3win_game_files(&folder, &exe);
        const std::string cache = std::string(folder) + "/content/content0/staticshaderDx12_0.cache";
        found = index_file(cache.c_str()) && index_file(exe);
        if (!found) fprintf(stderr, "[RED] w3dx: cannot prepare pipelines without %s and %s\n", cache.c_str(), exe);
    });
    if (found) {
        u_int64_t t0 = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
        u_int32_t common[WORDS] = {};
        int made = 0, failed = 0;
        for (const char *line : lines) {
            auto w = words_of(line);
            size_t one = 1;
            if (w[0] == "common") states(w, one, common);
            else if (w[1] == j->name) (make(j->device, j->signature, w, common) ? made : failed)++;
        }
        fprintf(stderr, "%sw3dx: %d pipelines of the engine prepared, %d could not be, %.1f s, root signature %s\n", failed ? "[RED] " : "",
                made, failed, (clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - t0) / 1e9, j->name);
    }
    j->signature->Release();
    j->device->Release();
    delete j;
    return nullptr;
}
} // namespace

// After the game made a root signature (recomp/com.py). W3_PREPARE_PIPELINES=0 leaves everything to the game.
void prepare_pipelines(ID3D12Device *device, const void *blob, size_t size, const void *signature) {
    static const bool off = w3_off("W3_PREPARE_PIPELINES");
    if (off) return;
    char name[17];
    snprintf(name, sizeof name, "%016llx", (unsigned long long)fnv(blob, size));
    static std::mutex lock;
    static std::unordered_map<std::string, bool> &waiting = *new std::unordered_map<std::string, bool>([] {
        std::unordered_map<std::string, bool> m;
        for (const char *line : lines) if (auto w = words_of(line); w[0] != "common") m[w[1]] = true;
        return m;
    }());
    {
        std::lock_guard g(lock);
        auto it = waiting.find(name);
        if (it == waiting.end() || !it->second) return;
        it->second = false;
    }
    auto *j = new Job{device, (ID3D12RootSignature *)signature, {}};
    memcpy(j->name, name, sizeof name);
    device->AddRef();
    j->signature->AddRef();
    pthread_attr_t a;
    pthread_attr_init(&a);
    pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
    pthread_attr_setstacksize(&a, 8 << 20);  // the shader converter runs here
    pthread_attr_set_qos_class_np(&a, QOS_CLASS_UTILITY, 0);
    pthread_t t;
    if (pthread_create(&t, &a, work, j)) { device->Release(); j->signature->Release(); delete j; }
    pthread_attr_destroy(&a);
}
