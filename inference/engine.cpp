// Bounded, deterministic FP32 inference fixture; CPU and CUDA share the model.
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <limits>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>
#ifdef IDR_INFERENCE_CUDA
#include <cuda_runtime.h>
#endif

namespace {
constexpr int inputs = 32, hidden = 64, outputs = 8, max_batch = 32;
constexpr int weights = inputs * hidden + hidden + hidden * outputs + outputs;
constexpr int workspace = max_batch * (inputs + hidden + outputs);
constexpr size_t bytes = sizeof(float) * (weights + workspace);
constexpr size_t max_line = 32768;
using Model = std::array<float, weights>;
static_assert(sizeof(float) == 4 && std::numeric_limits<float>::is_iec559,
              "checkpoint protocol requires IEEE-754 binary32");

// Payload is exact little-endian binary32 encoded as lowercase hex, not
// a filesystem path or unchecked serialized object.
int hex_digit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}
bool decode_checkpoint(const std::string &hex, Model &model) {
    if (hex.size() != weights * 8u) return false;
    for (size_t i = 0; i < model.size(); ++i) {
        uint32_t bits = 0;
        for (unsigned j = 0; j < 4; ++j) {
            const int hi = hex_digit(hex[i * 8 + j * 2]);
            const int lo = hex_digit(hex[i * 8 + j * 2 + 1]);
            if (hi < 0 || lo < 0) return false;
            bits |= static_cast<uint32_t>(hi * 16 + lo) << (8 * j);
        }
        std::memcpy(&model[i], &bits, sizeof(bits));
        if (!std::isfinite(model[i]) || std::fabs(model[i]) > 4) return false;
    }
    return true;
}

Model make_model(uint32_t seed) {
    Model model{};
    for (float &v : model) {
        seed = seed * 1664525u + 1013904223u;
        v = static_cast<float>(static_cast<int>((seed >> 24) & 255u) - 128) / 512.0f;
    }
    return model;
}

#ifdef IDR_INFERENCE_CUDA
void check(cudaError_t error) {
    if (error != cudaSuccess) throw std::runtime_error(cudaGetErrorString(error));
}
__global__ void layer(const float *x, const float *w, const float *bias,
                      float *y, int batch, int from, int to, bool relu) {
    int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i >= batch * to) return;
    int row = i / to, col = i % to;
    float sum = bias[col];
    for (int k = 0; k < from; ++k) sum += x[row * from + k] * w[col * from + k];
    y[i] = relu && sum < 0 ? 0 : sum;
}
#endif

class Engine {
    bool gpu_;
    size_t budget_;
    std::unique_ptr<Model> model_;
#ifdef IDR_INFERENCE_CUDA
    float *arena_ = nullptr;
#endif
    uint32_t seed_ = 0;
public:
    Engine(bool gpu, size_t budget) : gpu_(gpu), budget_(budget) {
        if (gpu_) {
#ifdef IDR_INFERENCE_CUDA
            int count = 0;
            check(cudaGetDeviceCount(&count));
            if (count < 1) throw std::runtime_error("no CUDA device");
            check(cudaSetDevice(0));
#else
            throw std::runtime_error("CUDA not compiled");
#endif
        }
    }
    ~Engine() {
#ifdef IDR_INFERENCE_CUDA
        if (arena_) cudaFree(arena_);
#endif
    }
    bool loaded() const { return bool(model_); }
    uint32_t seed() const { return seed_; }
    bool fits() const { return !gpu_ || budget_ >= bytes; }
    void load(uint32_t seed) {
        load_model(make_model(seed));
        seed_ = seed;
    }
    void load_model(const Model &model) {
        auto next = std::make_unique<Model>(model);
#ifdef IDR_INFERENCE_CUDA
        if (gpu_) {
            check(cudaMalloc(reinterpret_cast<void **>(&arena_), bytes));
            check(cudaMemcpy(arena_, next->data(), weights * sizeof(float), cudaMemcpyHostToDevice));
        }
#endif
        model_ = std::move(next);
    }
    void unload() {
#ifdef IDR_INFERENCE_CUDA
        if (arena_) {
            check(cudaFree(arena_));
            arena_ = nullptr;
        }
#endif
        model_.reset();
    }
    std::vector<float> run(const std::vector<float> &x, int n) {
        std::vector<float> y(n * outputs);
#ifdef IDR_INFERENCE_CUDA
        if (gpu_) {
            float *dx = arena_ + weights;
            float *dh = dx + max_batch * inputs;
            float *dy = dh + max_batch * hidden;
            check(cudaMemcpy(dx, x.data(), x.size() * sizeof(float), cudaMemcpyHostToDevice));
            layer<<<(n * hidden + 127) / 128, 128>>>(dx, arena_, arena_ + inputs * hidden,
                                                      dh, n, inputs, hidden, true);
            check(cudaGetLastError());
            layer<<<(n * outputs + 127) / 128, 128>>>(dh, arena_ + inputs * hidden + hidden,
                arena_ + weights - outputs, dy, n, hidden, outputs, false);
            check(cudaGetLastError());
            check(cudaMemcpy(y.data(), dy, y.size() * sizeof(float), cudaMemcpyDeviceToHost));
            return y;
        }
#endif
        std::array<float, hidden> h{};
        const auto &m = *model_;
        for (int row = 0; row < n; ++row) {
            for (int j = 0; j < hidden; ++j) {
                float sum = m[inputs * hidden + j];
                for (int k = 0; k < inputs; ++k)
                    sum += x[row * inputs + k] * m[j * inputs + k];
                h[j] = sum > 0 ? sum : 0;
            }
            for (int j = 0; j < outputs; ++j) {
                float sum = m[weights - outputs + j];
                for (int k = 0; k < hidden; ++k)
                    sum += h[k] * m[inputs * hidden + hidden + j * hidden + k];
                y[row * outputs + j] = sum;
            }
        }
        return y;
    }
};

bool end(std::istringstream &s) { s >> std::ws; return s.eof(); }
void err(const char *message) { std::cout << "ERR " << message << std::endl; }

// The protocol is local stdin/stdout, not a network endpoint. Even malformed
// lines have bounded storage. EOF in the middle of a line is a protocol error.
bool read_line(std::string &line, bool &oversized) {
    line.clear();
    oversized = false;
    char c;
    while (std::cin.get(c)) {
        if (c == '\n') return true;
        if (line.size() < max_line) line.push_back(c);
        else oversized = true;
    }
    return false;
}

int serve(Engine &engine, bool gpu) {
    std::cout << "READY " << (gpu ? "cuda" : "cpu") << ' ' << bytes << std::endl;
    std::string line;
    bool oversized;
    while (read_line(line, oversized)) {
        if (oversized) { err("line"); continue; }
        std::istringstream s(line);
        std::string command;
        s >> command;
        if (command == "LOAD") {
            uint64_t seed;
            if (!(s >> seed) || seed > UINT32_MAX || !end(s)) { err("seed"); continue; }
            if (engine.loaded()) { err("loaded"); continue; }
            if (!engine.fits()) { err("budget"); continue; }
            engine.load(static_cast<uint32_t>(seed));
            std::cout << "OK " << engine.seed() << std::endl;
        } else if (command == "LOAD_CHECKPOINT") {
            std::string hex;
            if (engine.loaded()) { err("loaded"); continue; }
            if (!engine.fits()) { err("budget"); continue; }
            Model decoded{};
            if (!(s >> hex) || !end(s) || !decode_checkpoint(hex, decoded)) {
                err("checkpoint"); continue;
            }
            engine.load_model(decoded);
            std::cout << "OK CHECKPOINT" << std::endl;
        } else if (command == "UNLOAD" && end(s)) {
            if (!engine.loaded()) { err("not_loaded"); continue; }
            engine.unload();
            std::cout << "OK" << std::endl;
        } else if (command == "RUN") {
            int n;
            if (!engine.loaded()) { err("not_loaded"); continue; }
            if (!(s >> n) || n < 1 || n > max_batch) { err("batch"); continue; }
            std::vector<float> x(n * inputs);
            bool valid = true;
            for (float &v : x)
                if (!(s >> v) || !std::isfinite(v) || std::fabs(v) > 16) { valid = false; break; }
            if (!valid || !end(s)) { err("input"); continue; }
            const auto y = engine.run(x, n);
            std::cout << "OK " << n << std::setprecision(9);
            for (float v : y) std::cout << ' ' << v;
            std::cout << std::endl;
        } else if (command == "QUIT" && end(s)) {
            std::cout << "OK" << std::endl;
            return 0;
        } else err("command");
    }
    return line.empty() && !oversized ? 0 : 2;
}
} // namespace

int main(int argc, char **argv) {
    if (argc != 3 || (std::string(argv[1]) != "cpu" && std::string(argv[1]) != "cuda")) {
        std::cerr << "usage: idr-inference {cpu|cuda} budget_bytes\n";
        return 2;
    }
    try {
        std::string amount(argv[2]);
        size_t parsed = 0;
        if (amount.empty() || amount.find_first_not_of("0123456789") != std::string::npos)
            throw std::invalid_argument("budget");
        unsigned long long budget = std::stoull(amount, &parsed);
        if (parsed != amount.size() || budget > std::numeric_limits<size_t>::max())
            throw std::invalid_argument("budget");
        bool gpu = std::string(argv[1]) == "cuda";
        Engine engine(gpu, static_cast<size_t>(budget));
        return serve(engine, gpu);
    } catch (const std::exception &e) {
        std::cerr << "inference engine failed: " << e.what() << '\n';
        return 3;
    }
}
