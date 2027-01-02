#include "LargeModel.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "ggml-backend.h"
#include "llama.h"
#include "mtmd.h"

#ifdef __ANDROID__
#include <dlfcn.h>
#include <sys/system_properties.h>
#endif

namespace {

constexpr int kContext = 4096;

double now()
{
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

void say(ggml_log_level level, const char* text, void*)
{
    static const bool all = std::getenv("SPEEDYNOTE_THOROUGH_LOG") != nullptr;
    if (all || level == GGML_LOG_LEVEL_ERROR) {
        std::fputs(text, stderr);
    }
}

/// Qualcomm's NPU, through llama.cpp's own library (android/build-phone-parts.sh). Only where it calculates with 16-bit
/// floating point: smaller chips of the same generations (8s, 7, 6) don't, and the text would be nonsense.
void addNpu()
{
#ifdef __ANDROID__
    struct Chip {
        const char* name;
        int number;
    };
    // 8 Gen 2, 8 Gen 3, 8 Elite, 8 Elite Gen 5
    constexpr Chip good[] = {{"SM8550", 519}, {"SM8650", 557}, {"SM8750", 618}, {"SM8850", 660}};
    char name[PROP_VALUE_MAX] = {};
    __system_property_get("ro.soc.model", name);
    int number = 0;
    if (!name[0]) {   // Waydroid doesn't know it, but the kernel does
        if (std::FILE* const file = std::fopen("/sys/devices/soc0/soc_id", "r")) {
            if (std::fscanf(file, "%d", &number) != 1) {
                number = 0;
            }
            std::fclose(file);
        }
    }
    bool isKnown = false;
    for (const Chip& one : good) {
        isKnown = isKnown || number == one.number || std::strncmp(name, one.name, std::strlen(one.name)) == 0;
    }
    if (!isKnown && !std::getenv("SPEEDYNOTE_ANY_NPU")) {
        return;
    }
    void* const bridge = dlopen("libspeedynote-npu-bridge.so", RTLD_NOW | RTLD_LOCAL);   // (PhoneNpu.cpp)
    const auto isThere = bridge ? reinterpret_cast<bool (*)()>(dlsym(bridge, "speedynote_npu")) : nullptr;
    if (!isThere || !isThere()) {
        return;
    }
    void* const library = dlopen("libspeedynote-npu.so", RTLD_NOW | RTLD_LOCAL);
    if (const auto registry = library ? reinterpret_cast<ggml_backend_reg_t (*)()>(dlsym(library, "ggml_backend_hexagon_reg")) : nullptr) {
        ggml_backend_register(registry());
    }
#endif
}

bool isNpu(ggml_backend_dev_t device)
{
    return std::strncmp(ggml_backend_dev_name(device), "HTP", 3) == 0;
}

void loadParts()
{
    static const bool once = [] {
        llama_log_set(say, nullptr);
        mtmd_log_set(say, nullptr);
        addNpu();   // first: it is the fastest
        ggml_backend_load_all();
        llama_backend_init();
        return true;
    }();
    (void)once;
}

bool isAdreno(ggml_backend_dev_t device)
{
    return std::strstr(ggml_backend_dev_description(device), "Adreno") != nullptr;
}

bool isGood(ggml_backend_dev_t device)
{
    const auto type = ggml_backend_dev_type(device);
    if (type != GGML_BACKEND_DEVICE_TYPE_GPU && type != GGML_BACKEND_DEVICE_TYPE_IGPU) {
        return false;
    }
#ifdef _WIN32
    if (isAdreno(device)) {
        return false;   // Qualcomm's own driver, slower than the processor. On Android and Linux it is Mesa's (PhoneVulkan.cpp)
    }
#endif
    const char* const what = ggml_backend_dev_description(device);
    return !std::strstr(what, "llvmpipe") && !std::strstr(what, "SwiftShader");   // drawn by the processor
}

/// The end of the text comes again and again
bool repeats(const std::vector<llama_token>& tokens)
{
    const int count = int(tokens.size());
    for (int length = 1; length <= 24; ++length) {
        const int times = length == 1 ? 16 : length < 4 ? 8 : 5;
        if (count < length * times) {
            continue;
        }
        bool same = true;
        for (int i = count - length * (times - 1); same && i < count; ++i) {
            same = tokens[size_t(i)] == tokens[size_t(i - length)];
        }
        if (same) {
            return true;
        }
    }
    return false;
}

} // namespace

struct LargeModel::Parts {
    llama_model* model = nullptr;
    llama_context* context = nullptr;
    mtmd_context* pictures = nullptr;
    llama_batch_ext* batch = nullptr;
    const std::atomic<bool>* stop = nullptr;

    ~Parts()
    {
        if (batch) {
            llama_batch_ext_free(batch);
        }
        if (pictures) {
            mtmd_free(pictures);
        }
        if (context) {
            llama_free(context);
        }
        if (model) {
            llama_model_free(model);
        }
    }

    bool addTokens(const llama_token* tokens, size_t count, llama_pos& at, bool isLast)
    {
        llama_batch_ext_clear(batch);
        int32_t index = -1;
        for (size_t i = 0; i < count; ++i) {
            index = llama_batch_ext_add_token(batch, 0, tokens[i]);
            if (index < 0) {
                return false;
            }
            const llama_pos pos = at++;
            llama_batch_ext_set_pos(batch, index, &pos);
        }
        if (isLast && index >= 0) {
            llama_batch_ext_set_output_logits(batch, index, true);
        }
        return count == 0 || llama_process(context, LLAMA_PROCESS_TYPE_DECODE, batch) == 0;
    }

    bool addPicture(const mtmd_input_chunk* chunk, llama_pos& at)
    {
        mtmd_batch* const own = mtmd_batch_init(pictures);
        bool good = mtmd_batch_add_chunk(own, chunk) == 0 && !*stop && mtmd_batch_encode(own) == 0 && !*stop;
        const int count = int(mtmd_input_chunk_get_n_tokens(chunk)), most = int(llama_n_batch(context));
        for (int from = 0; good && from < count; from += most) {
            llama_batch_ext_clear(batch);
            good = mtmd_batch_transfer_output(own, chunk, batch, 0, at, from, std::min(most, count - from)) >= 0
                && llama_process(context, LLAMA_PROCESS_TYPE_DECODE, batch) == 0;
        }
        mtmd_batch_free(own);
        at += mtmd_input_chunk_get_n_pos(chunk);
        return good;
    }
};

LargeModel::LargeModel() = default;
LargeModel::~LargeModel() = default;

std::vector<LargeModel::Device> LargeModel::devices()
{
    loadParts();
    std::vector<Device> list;
    const auto add = [&list](ggml_backend_dev_t device, bool isProcessor) {
        size_t free = 0, total = 0;
        // The NPU uses the same memory as the processor, and doesn't say how much there is
        ggml_backend_dev_memory(isNpu(device) ? ggml_backend_dev_by_type(GGML_BACKEND_DEVICE_TYPE_CPU) : device, &free, &total);
#ifdef __ANDROID__
        // What a phone's graphics chip or NPU works with can't be put aside. With 4 GB, Android would close other apps for it
        if (!isProcessor) {
            size_t phoneFree = 0, phone = 0;
            ggml_backend_dev_memory(ggml_backend_dev_by_type(GGML_BACKEND_DEVICE_TYPE_CPU), &phoneFree, &phone);
            if (phone < size_t(5500000000)) {
                return;
            }
        }
#endif
        list.push_back({ggml_backend_dev_name(device), isNpu(device) ? "Hexagon NPU" : ggml_backend_dev_description(device), isProcessor, free});
    };
    for (const auto wanted : {GGML_BACKEND_DEVICE_TYPE_GPU, GGML_BACKEND_DEVICE_TYPE_IGPU}) {
        for (size_t i = 0; i < ggml_backend_dev_count(); ++i) {
            if (const auto device = ggml_backend_dev_get(i); ggml_backend_dev_type(device) == wanted && isGood(device)) {
                add(device, false);
            }
        }
    }
    if (const auto processor = ggml_backend_dev_by_type(GGML_BACKEND_DEVICE_TYPE_CPU)) {
        add(processor, true);
    }
    return list;
}

bool LargeModel::load(const Files& files, const std::string& device, int threads, std::string& failure)
{
    loadParts();
    m = std::make_unique<Parts>();
    ggml_backend_dev_t on = nullptr;
    if (!device.empty()) {
        on = ggml_backend_dev_by_name(device.c_str());
        if (!on) {
            failure = "no device " + device;
            return false;
        }
    }
    // A phone's graphics chip is much faster with the picture, but slower with the text: word by word, it has little to do at once
    const ggml_backend_dev_t textOn = on && !isAdreno(on) ? on : nullptr;
    ggml_backend_dev_t only[] = {textOn, nullptr};

    llama_model_params modelParams = llama_model_default_params();
    modelParams.devices = only;
    modelParams.n_gpu_layers = textOn ? -1 : 0;
    m->model = llama_model_load_from_file(files.text.c_str(), modelParams);
    if (!m->model) {
        failure = "the model can't be loaded";
        return false;
    }
    llama_context_params contextParams = llama_context_default_params();
    contextParams.n_ctx = kContext;
    contextParams.n_batch = 1024;
    contextParams.n_ubatch = 512;
    contextParams.n_seq_max = 1;
    contextParams.n_threads = threads;
    contextParams.n_threads_batch = threads;
    contextParams.offload_kqv = textOn != nullptr;
    contextParams.op_offload = textOn != nullptr;
    m->context = llama_init_from_model(m->model, contextParams);
    if (!m->context) {
        failure = "not enough memory";
        return false;
    }
    mtmd_context_params pictureParams = mtmd_context_params_default();
    pictureParams.use_gpu = on != nullptr;
    pictureParams.device = on;
    pictureParams.print_timings = false;
    pictureParams.n_threads = threads;
    pictureParams.warmup = false;
    m->pictures = mtmd_init_from_file(files.pictures.c_str(), m->model, pictureParams);
    if (!m->pictures || !mtmd_support_vision(m->pictures)) {
        failure = "the second part of the model can't be loaded";
        return false;
    }
    m->batch = llama_batch_ext_init(m->context);
    return m->batch != nullptr;
}

LargeModel::Answer LargeModel::read(const Picture& picture, int longest, const std::atomic<bool>& stop)
{
    Answer answer;
    if (!m || !m->batch || picture.width <= 0 || picture.height <= 0 || picture.gray.size() != size_t(picture.width) * size_t(picture.height)) {
        answer.failure = "nothing to read";
        return answer;
    }
    m->stop = &stop;
    llama_set_abort_callback(m->context, [](void* data) { return static_cast<const std::atomic<bool>*>(data)->load(); }, const_cast<std::atomic<bool>*>(&stop));
    llama_memory_clear(llama_get_memory(m->context), true);

    const double begin = now();
    std::vector<uint8_t> colours(picture.gray.size() * 3);
    for (size_t i = 0; i < picture.gray.size(); ++i) {
        std::memset(&colours[i * 3], picture.gray[i], 3);
    }
    mtmd_bitmap* const bitmap = mtmd_bitmap_init(uint32_t(picture.width), uint32_t(picture.height), colours.data());
    const std::string prompt = "<|begin_of_sentence|>User: " + std::string(mtmd_default_marker()) + "OCR:\nAssistant:\n";
    mtmd_input_text text{};
    text.text = prompt.c_str();
    text.text_len = prompt.size();
    text.add_special = false;
    text.parse_special = true;
    mtmd_input_chunks* const chunks = mtmd_input_chunks_init();
    bool good = mtmd_tokenize(m->pictures, chunks, &text, &bitmap, 1) == 0;
    llama_pos at = 0;
    const size_t count = good ? mtmd_input_chunks_size(chunks) : 0;
    for (size_t i = 0; good && i < count; ++i) {
        const mtmd_input_chunk* const chunk = mtmd_input_chunks_get(chunks, i);
        if (mtmd_input_chunk_get_type(chunk) == MTMD_INPUT_CHUNK_TYPE_TEXT) {
            size_t size = 0;
            const llama_token* const tokens = mtmd_input_chunk_get_tokens_text(chunk, &size);
            good = m->addTokens(tokens, size, at, i + 1 == count);
        } else {
            good = m->addPicture(chunk, at);
        }
    }
    mtmd_input_chunks_free(chunks);
    mtmd_bitmap_free(bitmap);
    answer.msPicture = now() - begin;

    const llama_vocab* const vocab = llama_model_get_vocab(m->model);
    const int words = llama_vocab_n_tokens(vocab);
    std::vector<llama_token> tokens;
    while (good && !stop && int(tokens.size()) < longest && at < kContext) {
        const float* const scores = llama_get_logits_ith(m->context, -1);
        if (!scores) {
            good = false;
            break;
        }
        const int best = int(std::max_element(scores, scores + words) - scores);
        if (llama_vocab_is_eog(vocab, best)) {
            answer.isWhole = true;
            break;
        }
        double sum = 0;
        for (int i = 0; i < words; ++i) {
            sum += std::exp(double(scores[i] - scores[best]));
        }
        char piece[256];
        const int length = llama_token_to_piece(vocab, best, piece, sizeof piece, 0, false);
        answer.pieces.push_back({std::string(piece, size_t(std::max(0, length))), float(1 / sum)});
        tokens.push_back(best);
        if (repeats(tokens)) {
            break;
        }
        good = m->addTokens(&tokens.back(), 1, at, true);
    }
    answer.msText = now() - begin - answer.msPicture;
    if (!good && !stop) {
        answer.failure = "it couldn't be calculated";
    }
    return answer;
}
