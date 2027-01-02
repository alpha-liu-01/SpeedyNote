// ============================================================================
// speedynote-thorough - reads pictures of handwriting for SpeedyNote
// ============================================================================
// Started by the app when somebody asks for "Read thoroughly", and ended when there is
// nothing more to read. It opens the two files of the model and nothing else, and has no
// business with the network.
//
//   speedynote-thorough --devices
//   speedynote-thorough <text.gguf> <pictures.gguf> [--device name] [--threads n]
//
// It is asked on its input:
//   read <number> <width> <height> <longest answer>\n   and width x height bytes, 255: paper
//   stop <number>\n                                     that one isn't wanted any more
// and says, each with its length in bytes before the line ends:
//   ready 0 <length>\n<device>
//   text <number> <length> <whole 0|1> <ms picture> <ms text>\n<pieces>
//       (each piece: its length, how sure in thousandths, a colon, and the piece itself)
//   failed <number> <length>\n<why>
// When its input ends, it ends as well.
// ============================================================================

#include "LargeModel.h"

#include <algorithm>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <thread>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <windows.h>
#else
#include <csignal>
#include <sys/resource.h>
#include <unistd.h>
#endif
#ifdef __linux__
#include <sys/prctl.h>
#endif

namespace {

struct Wanted {
    int number = 0, longest = 0;
    LargeModel::Picture picture;
};

std::mutex mutex;
std::condition_variable wake;
std::deque<Wanted> waiting;
std::atomic<bool> stop{false};
int reading = 0;  // its number

[[noreturn]] void leave(int code)
{
    std::fflush(stdout);
    std::_Exit(code);  // nobody waits for what is being calculated
}

/// Everything else on the computer comes first
void stepBack()
{
#ifdef _WIN32
    SetPriorityClass(GetCurrentProcess(), IDLE_PRIORITY_CLASS);
#else
    setpriority(PRIO_PROCESS, 0, 15);
    std::signal(SIGPIPE, SIG_IGN);
#endif
#ifdef __linux__
    prctl(PR_SET_PDEATHSIG, SIGKILL);  // also while it is being held
    // If memory runs out, the system takes this program and not the app with the notebook
    if (std::FILE* const file = std::fopen("/proc/self/oom_score_adj", "w")) {
        std::fputs("900", file);
        std::fclose(file);
    }
#endif
}

/// Half of the cores. Phones and tablets have a few fast ones and some slow ones: with the fast ones alone
/// it is nearly as quick, and stays cooler
int usualThreads()
{
    const int all = int(std::thread::hardware_concurrency()), half = std::max(1, all / 2);
#ifdef __linux__
    std::vector<long> speeds;
    for (int i = 0; i < all; ++i) {
        const std::string path = "/sys/devices/system/cpu/cpu" + std::to_string(i) + "/cpufreq/cpuinfo_max_freq";
        long speed = 0;
        if (std::FILE* const file = std::fopen(path.c_str(), "r")) {
            if (std::fscanf(file, "%ld", &speed) != 1) {
                speed = 0;
            }
            std::fclose(file);
        }
        if (speed <= 0) {
            return half;
        }
        speeds.push_back(speed);
    }
    if (!speeds.empty()) {
        const long most = *std::max_element(speeds.begin(), speeds.end());
        const int fast = int(std::count_if(speeds.begin(), speeds.end(), [most](long speed) { return speed * 10 >= most * 9; }));
        return std::max(std::min(2, all), std::min(fast, half));
    }
#endif
    return half;
}

/// The app's questions, on a thread of their own
void takeQuestions()
{
    char line[256];
    while (std::fgets(line, sizeof line, stdin)) {
        int number = 0, width = 0, height = 0, longest = 0;
        if (std::sscanf(line, "read %d %d %d %d", &number, &width, &height, &longest) == 4) {
            if (width <= 0 || height <= 0 || width > 8192 || height > 8192) {
                leave(3);
            }
            Wanted wanted;
            wanted.number = number;
            wanted.longest = std::clamp(longest, 1, 2000);
            wanted.picture.width = width;
            wanted.picture.height = height;
            wanted.picture.gray.resize(size_t(width) * size_t(height));
            if (std::fread(wanted.picture.gray.data(), 1, wanted.picture.gray.size(), stdin) != wanted.picture.gray.size()) {
                break;
            }
            const std::lock_guard<std::mutex> lock(mutex);
            waiting.push_back(std::move(wanted));
            wake.notify_one();
        } else if (std::sscanf(line, "stop %d", &number) == 1) {
            const std::lock_guard<std::mutex> lock(mutex);
            waiting.erase(std::remove_if(waiting.begin(), waiting.end(), [number](const Wanted& w) { return w.number == number; }), waiting.end());
            if (reading == number) {
                stop = true;
            }
        }
    }
    leave(0);
}

void tell(const std::string& line, const std::string& more)
{
    std::fwrite(line.data(), 1, line.size(), stdout);
    std::fputc('\n', stdout);
    std::fwrite(more.data(), 1, more.size(), stdout);
    std::fflush(stdout);
}

} // namespace

int main(int count, char** words)
{
#ifdef _WIN32
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
#endif
    stepBack();
    std::string files[2], device;
    int given = 0, threads = 0;
    for (int i = 1; i < count; ++i) {
        const std::string word = words[i];
        if (word == "--devices") {
            for (const LargeModel::Device& one : LargeModel::devices()) {
                std::printf("%s\t%d\t%zu\t%s\n", one.name.c_str(), one.isProcessor ? 1 : 0, one.freeMemory, one.description.c_str());
            }
            return 0;
        }
        if (word == "--device" && i + 1 < count) {
            device = words[++i];
        } else if (word == "--threads" && i + 1 < count) {
            threads = std::atoi(words[++i]);
        } else if (given < 2) {
            files[given++] = word;
        }
    }
    if (given < 2) {
        std::fprintf(stderr, "speedynote-thorough <text.gguf> <pictures.gguf> [--device name] [--threads n]\n");
        return 2;
    }
    if (threads <= 0) {
        threads = usualThreads();
    }
    std::thread(takeQuestions).detach();

    LargeModel model;
    std::string failure;
    if (!model.load({files[0], files[1]}, device, threads, failure)) {
        tell("failed 0 " + std::to_string(failure.size()), failure);
        leave(1);
    }
    tell("ready 0 " + std::to_string(device.size()), device);

    for (;;) {
        Wanted wanted;
        {
            std::unique_lock<std::mutex> lock(mutex);
            reading = 0;
            wake.wait(lock, [] { return !waiting.empty(); });
            wanted = std::move(waiting.front());
            waiting.pop_front();
            stop = false;
            reading = wanted.number;
        }
        const LargeModel::Answer answer = model.read(wanted.picture, wanted.longest, stop);
        const std::string number = std::to_string(wanted.number);
        if (!answer.failure.empty()) {
            tell("failed " + number + ' ' + std::to_string(answer.failure.size()), answer.failure);
            continue;
        }
        std::string pieces;
        for (const LargeModel::Piece& piece : answer.pieces) {
            pieces += std::to_string(piece.text.size()) + ' ' + std::to_string(int(piece.sure * 1000 + 0.5f)) + ':' + piece.text;
        }
        tell("text " + number + ' ' + std::to_string(pieces.size()) + (answer.isWhole && !stop ? " 1 " : " 0 ")
                 + std::to_string(int(answer.msPicture)) + ' ' + std::to_string(int(answer.msText)), pieces);
    }
}
