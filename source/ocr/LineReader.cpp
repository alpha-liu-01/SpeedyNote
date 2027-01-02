#include "LineReader.h"

#include "CjkText.h"

#include "datareader.h"
#include "net.h"

#include <QFile>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <utility>

extern "C" {
extern const unsigned char sn_reader_begin[];
extern const unsigned char sn_reader_end[];
}

namespace {

/// The parts of the file, see tools/reader/make_model.py
struct File {
    const unsigned char* plan = nullptr;
    const unsigned char* signs = nullptr;
    const unsigned char* weights = nullptr;
    size_t planSize = 0, signsSize = 0, weightsSize = 0;

    File(const unsigned char* data, size_t size)
    {
        const auto number = [data](size_t at) {
            const unsigned char* p = data + at;
            return size_t(p[0]) | size_t(p[1]) << 8 | size_t(p[2]) << 16 | size_t(p[3]) << 24;
        };
        if (size < 20 || std::memcmp(data, "SNRD", 4) != 0 || number(4) != 1) {
            return;
        }
        const size_t sizes[3] = {number(8), number(12), number(16)};
        const unsigned char* parts[3] = {};
        size_t at = 20;
        for (int i = 0; i < 3; ++i) {
            at = (at + 15) / 16 * 16;
            if (at > size || sizes[i] > size - at) {
                return;
            }
            parts[i] = data + at;
            at += sizes[i];
        }
        plan = parts[0];
        signs = parts[1];
        weights = parts[2];
        planSize = sizes[0];
        signsSize = sizes[1];
        weightsSize = sizes[2];
    }
};

} // namespace

struct LineReader::Net {
    QByteArray file;    ///< Some of its weights are used where they are
    ncnn::Net net;
    QStringList signs;  ///< The first one is "nothing"
};

LineReader::LineReader() = default;
LineReader::~LineReader() = default;

std::unique_ptr<LineReader::Net> LineReader::make(const unsigned char* data, size_t size)
{
    const File file(data, size);
    // The plan is a text that ends with a zero
    if (!file.weights || file.planSize == 0 || file.plan[file.planSize - 1] != 0) {
        return nullptr;
    }
    auto net = std::make_unique<Net>();
    ncnn::Option& option = net->net.opt;
    option.num_threads = 1;
    option.lightmode = true;
    option.use_vulkan_compute = false;
    option.use_sgemm_convolution = false;  // 3 % faster, and 60 MB more for long lines
    // 16 bit would be faster on some devices, and give another text there
    option.use_fp16_packed = option.use_fp16_storage = option.use_fp16_arithmetic = false;
    option.use_bf16_packed = option.use_bf16_storage = false;
    const unsigned char* plan = file.plan;
    const unsigned char* weights = file.weights;
    const ncnn::DataReaderFromMemory planReader(plan, file.planSize), weightsReader(weights, file.weightsSize);
    if (net->net.load_param(planReader) != 0 || net->net.load_model(weightsReader) != 0) {
        return nullptr;
    }
    net->signs.append(QString());
    net->signs += QString::fromUtf8(reinterpret_cast<const char*>(file.signs), qsizetype(file.signsSize)).split(QLatin1Char('\n'));
    return net;
}

bool LineReader::load()
{
    if (isLoaded()) {
        return true;
    }
    if (m_failed) {
        return false;
    }
    std::unique_ptr<Net> own = make(sn_reader_begin, size_t(sn_reader_end - sn_reader_begin));
    if (!own) {
        m_failed = true;
        return false;
    }
    m_nets.push_back(std::move(own));
    m_words = std::make_unique<LineWords>(m_nets.front()->signs);
    m_broken.clear();
    for (const QString& path : std::as_const(m_also)) {
        QFile file(path);
        const QByteArray data = file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
        if (std::unique_ptr<Net> net = make(reinterpret_cast<const unsigned char*>(data.constData()), size_t(data.size()))) {
            net->file = data;
            m_nets.push_back(std::move(net));
        } else {
            m_broken.append(path);
        }
    }
    return true;
}

void LineReader::setAlso(const QStringList& files)
{
    if (files != m_also) {
        m_also = files;
        m_broken.clear();
        unload();
    }
}

void LineReader::unload()
{
    m_nets.clear();
    m_words.reset();
}

// ============================================================================
// A picture
// ============================================================================

double LineReader::Reading::sure() const
{
    double sum = 0;
    for (const Sign& sign : signs) {
        sum += sign.sure;
    }
    return signs.isEmpty() ? 0 : sum / double(signs.size());
}

LineReader::Reading LineReader::look(const Net& net, const LinePicture& picture)
{
    Reading reading;
    reading.net = &net;
    reading.place.width = picture.width;
    reading.place.left = picture.left;
    reading.place.scale = picture.scale;
    m_stopped = m_stopped || (m_pause && !m_pause());
    if (m_stopped) {
        return reading;
    }
    ncnn::Mat in(picture.width, LinePicture::kHeight, 3);
    if (in.empty()) {
        m_failed = true;
        return reading;
    }
    float* first = in.channel(0);
    for (size_t i = 0; i < picture.ink.size(); ++i) {
        first[i] = 1 - 2 * picture.ink[i];
    }
    for (int c = 1; c < 3; ++c) {
        std::copy(first, first + picture.ink.size(), static_cast<float*>(in.channel(c)));
    }
    ncnn::Mat out;
    ncnn::Extractor extractor = net.net.create_extractor();
    if (extractor.input("in0", in) != 0 || extractor.extract("out0", out) != 0 || out.w != int(net.signs.size())) {
        m_failed = true;
        return reading;
    }

    // ----- The likeliest signs of each column. The first one of all is "nothing" -----
    constexpr size_t kChoices = 16;
    reading.columns.reserve(size_t(out.h));
    for (int t = 0; t < out.h; ++t) {
        const float* row = out.row(t);
        std::vector<Choice> best;
        for (int k = 0; k < out.w; ++k) {
            if (row[k] < 0.0001f || (best.size() == kChoices && row[k] <= best.back().sure)) {
                continue;
            }
            best.insert(std::find_if(best.begin(), best.end(), [&](const Choice& c) { return c.sure < row[k]; }), {k, row[k]});
            if (best.size() > kChoices) {
                best.pop_back();
            }
        }
        if (best.empty()) {
            best.push_back({0, 1.f});
        }
        reading.columns.push_back(std::move(best));
    }

    // ----- The same sign in columns side by side is one -----
    int last = 0;
    for (int t = 0; t < out.h; ++t) {
        const Choice& choice = reading.columns[size_t(t)].front();
        reading.doubt -= std::log(std::max(double(choice.sure), 1e-6));
        if (choice.sign != 0 && choice.sign == last) {
            Sign& own = reading.signs.last();
            own.last = t;
            own.sure = std::max(own.sure, double(choice.sure));
        } else if (choice.sign != 0) {
            Sign sign;
            sign.text = net.signs[choice.sign];
            sign.first = sign.last = t;
            sign.sure = double(choice.sure);
            reading.signs.append(sign);
        }
        last = choice.sign;
    }
    return reading;
}

/// Where the signs are along the line, and which may have dots
void LineReader::findPlaces(Reading& reading)
{
    const int columns = int(reading.columns.size());
    for (Sign& sign : reading.signs) {
        static const QString plain = QStringLiteral("aouAOU"), dotted = QStringLiteral("äöüÄÖÜ"), barred = QStringLiteral("āōūĀŌŪ");
        const qsizetype which = sign.text.size() == 1 ? plain.indexOf(sign.text) : -1;
        for (int t = std::max(0, sign.first - 1); which >= 0 && t <= std::min(sign.last + 1, columns - 1); ++t) {
            for (const Choice& choice : reading.columns[size_t(t)]) {
                const QString& other = reading.net->signs[choice.sign];
                sign.mayHaveDots = sign.mayHaveDots || (choice.sure >= 0.001f && (other == dotted[which] || other == barred[which]));
            }
        }
    }

    // The network points at the middle, and between two is the border
    const double step = double(reading.place.width) / std::max(columns, 1);
    const auto middle = [](const Sign& sign) { return (sign.first + sign.last + 1) / 2.0; };
    const auto wide = [](const Sign& sign) { return !sign.text.isEmpty() && isCjkLikeChar(sign.text[0]) ? 2.0 : 1.0; };
    double edge = 0;
    for (qsizetype i = 0; i < reading.signs.size(); ++i) {
        Sign& own = reading.signs[i];
        own.from = reading.place.along(edge * step);
        edge = columns;
        if (i + 1 < reading.signs.size()) {
            const Sign& next = reading.signs[i + 1];
            edge = middle(own) + (middle(next) - middle(own)) * wide(own) / (wide(own) + wide(next));
        }
        own.to = reading.place.along(edge * step);
    }
}

/// Puts words in the place of what only looks like one
void LineReader::useWords(std::vector<Reading>& line)
{
    std::vector<LineWords::Part> parts;
    std::vector<size_t> whose;
    for (size_t i = 0; i < line.size(); ++i) {
        if (line[i].net != m_nets.front().get()) {
            continue;  // the further scripts have no lists yet
        }
        LineWords::Part part{&line[i].columns, {}};
        for (const Sign& sign : std::as_const(line[i].signs)) {
            part.signs.push_back({sign.text, sign.first, sign.last, sign.sure});
        }
        parts.push_back(std::move(part));
        whose.push_back(i);
    }
    std::vector<LineWords::Word> words = m_words->of(parts);
    for (size_t p = 0; p < parts.size(); ++p) {
        Reading& reading = line[whose[p]];
        QVector<Sign> signs;
        int at = 0;
        for (LineWords::Word& word : words) {
            if (word.part != int(p)) {
                continue;
            }
            signs += reading.signs.mid(at, word.from - at);
            at = word.to;
            const int from = int(signs.size());
            if (word.isNew) {
                for (const LineWords::Sign& own : word.signs) {
                    Sign sign;
                    sign.text = own.text;
                    sign.first = own.first;
                    sign.last = own.last;
                    sign.sure = own.sure;
                    signs.append(sign);
                }
            } else {
                signs += reading.signs.mid(word.from, word.to - word.from);
            }
            word.from = from;
            word.to = int(signs.size());
            for (int i = from; word.isKnown && i < word.to; ++i) {
                signs[i].sure = word.sure;  // of the word, as its letters may be anything
            }
            reading.words.push_back(std::move(word));
        }
        reading.signs = signs + reading.signs.mid(at);
    }
}

QStringList LineReader::others(const Reading& reading, int from, int to) const
{
    // All that the columns of these signs may say, the best first. What ends with nothing and
    // what ends with its last sign is counted apart, as "ll" needs something between
    const int begin = from > 0 ? reading.signs[from - 1].last + 1 : 0;
    const int end = to < reading.signs.size() ? reading.signs[to].first : int(reading.columns.size());
    struct Chance {
        double nothing = 0, sign = 0;
        double all() const { return nothing + sign; }
    };
    using Signs = std::vector<int>;
    std::map<Signs, Chance> ways{{Signs(), Chance{1, 0}}};
    constexpr size_t kWays = 12, kMostChoices = 6;
    for (int t = begin; t < end; ++t) {
        const std::vector<Choice>& column = reading.columns[size_t(t)];
        if (column.front().sign == 0 && column.front().sure > 0.999f) {
            for (auto& [signs, chance] : ways) {
                chance = {chance.all(), 0};
            }
            continue;
        }
        std::map<Signs, Chance> next;
        for (const auto& [signs, chance] : ways) {
            for (size_t c = 0; c < std::min(column.size(), kMostChoices); ++c) {
                const Choice& choice = column[c];
                const double sure = double(choice.sure);
                if (choice.sign == 0) {
                    next[signs].nothing += chance.all() * sure;
                    continue;
                }
                Signs longer = signs;
                longer.push_back(choice.sign);
                if (!signs.empty() && signs.back() == choice.sign) {
                    next[signs].sign += chance.sign * sure;
                    next[longer].sign += chance.nothing * sure;
                } else {
                    next[longer].sign += chance.all() * sure;
                }
            }
        }
        std::vector<std::pair<double, const Signs*>> order;
        for (const auto& [signs, chance] : next) {
            order.push_back({chance.all(), &signs});
        }
        std::sort(order.begin(), order.end(), [](const auto& a, const auto& b) { return a.first != b.first ? a.first > b.first : *a.second < *b.second; });
        ways.clear();
        for (size_t i = 0; i < std::min(order.size(), kWays); ++i) {
            ways.emplace(*order[i].second, next[*order[i].second]);
        }
    }
    std::vector<std::pair<double, QString>> found;
    double all = 0;
    for (const auto& [signs, chance] : ways) {
        QString text;
        for (const int sign : signs) {
            text += reading.net->signs[sign];
        }
        found.push_back({chance.all(), text.trimmed()});
        all += chance.all();
    }
    std::sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.first != b.first ? a.first > b.first : a.second < b.second; });
    QString own;
    for (int i = from; i < to; ++i) {
        own += reading.signs[i].text;
    }
    QStringList texts;
    for (const auto& [chance, text] : found) {
        if (chance < 0.01 * all || texts.size() >= 3) {
            break;
        }
        if (!text.isEmpty() && text != own && !text.contains(QLatin1Char(' ')) && !texts.contains(text)) {
            texts.append(text);
        }
    }
    return texts;
}

// ============================================================================
// A line
// ============================================================================

double LineReader::doubt(const std::vector<Reading>& readings)
{
    double sum = 0, signs = 0;
    for (const Reading& reading : readings) {
        sum += reading.doubt;
        signs += double(reading.signs.size());
    }
    return sum / std::max(signs, 0.5);
}

/// Most lines are read well at once. In others the small letters are still too small, as in
/// writing with long loops: then a closer look, and the surer one of the two counts
std::vector<LineReader::Reading> LineReader::look(const Net& net, const std::vector<LinePicture::Stroke>& line, const LinePicture& picture)
{
    constexpr double kUnsure = 0.9;
    std::vector<Reading> first{look(net, picture)};
    if (m_failed || m_stopped || first.front().sure() >= kUnsure) {
        return first;
    }
    const std::vector<LinePicture> closer = LinePicture::of(line, LinePicture::kCloser);
    if (std::none_of(closer.begin(), closer.end(), [&](const LinePicture& other) { return other.scale > picture.scale * 1.02; })) {
        return first;  // nothing was cut off
    }
    std::vector<Reading> second;
    for (const LinePicture& other : closer) {
        second.push_back(look(net, other));
    }
    return doubt(second) < doubt(first) ? second : first;
}

/// How many letters are in a script that the network of the program doesn't know, or hardly (Greek).
/// None if they aren't most of it: 中土上下 looks a little like "Φ+ΕT-"
static int lettersOfOtherScript(const QString& text)
{
    int signs = 0, other = 0;
    for (const QChar sign : text) {
        signs += !sign.isSpace() && !sign.isDigit() && !sign.isPunct();
        other += sign.isLetter() && sign.script() != QChar::Script_Latin && sign.script() != QChar::Script_Common && !isCjkLikeChar(sign);
    }
    return other * 2 > signs ? other : 0;
}

/// The networks for other scripts come first. They know theirs: in 1,500 lines of English, German and
/// Chinese, they found it once. The program's own doesn't know what it doesn't know, and is quite
/// sure of "Kynumb" for "Купить". So how sure they are is no measure between them, but for a few
/// letters, where 中 may be Φ
std::vector<LineReader::Reading> LineReader::look(const std::vector<LinePicture::Stroke>& line, const LinePicture& picture)
{
    constexpr double kGuess = 0.4;
    constexpr int kFew = 4;
    std::vector<Reading> best;
    int letters = 0;
    for (size_t i = 1; i < m_nets.size(); ++i) {
        std::vector<Reading> found = look(*m_nets[i], line, picture);
        if (m_failed || m_stopped) {
            return found;
        }
        QString text;
        double sure = 0, signs = 0;
        for (const Reading& reading : found) {
            for (const Sign& sign : reading.signs) {
                text += sign.text;
                sure += sign.sure;
                ++signs;
            }
        }
        const int own = lettersOfOtherScript(text);
        if (own > 0 && sure > kGuess * signs && (best.empty() || doubt(found) < doubt(best))) {
            best = std::move(found);
            letters = own;
        }
    }
    if (letters >= kFew) {
        return best;
    }
    std::vector<Reading> ours = look(*m_nets.front(), line, picture);
    return best.empty() || m_failed || m_stopped || doubt(ours) <= doubt(best) ? ours : best;
}

/// The network often overlooks the dots of ä, ö and ü. In the strokes they are easy to see: two
/// small ones side by side above an a, o or u, or a short bar instead, as many people write
/// them. They don't touch anything, and aren't the dot of an i beside it
static void addDots(QVector<LineReader::Word>& words, const std::vector<LinePicture::Stroke>& line)
{
    const LinePicture::Small small = LinePicture::smallLetters(line);
    const double height = small.height();
    struct Mark {
        double from, to, y;
        bool isBar;
        bool taken = false;
        double x() const { return (from + to) / 2; }
    };
    struct Box {
        double x0 = 1e18, x1 = -1e18, y0 = 1e18, y1 = -1e18;
    };
    std::vector<Box> boxes;
    for (const LinePicture::Stroke& stroke : line) {
        Box box;
        for (const LinePicture::Point& point : stroke) {
            box.x0 = std::min(box.x0, point.x);
            box.x1 = std::max(box.x1, point.x);
            box.y0 = std::min(box.y0, point.y);
            box.y1 = std::max(box.y1, point.y);
        }
        boxes.push_back(box);
    }
    const auto isFree = [&](size_t own) {
        const double room = 0.12 * height;
        const Box& box = boxes[own];
        for (size_t i = 0; i < line.size(); ++i) {
            const Box& other = boxes[i];
            if (i == own || other.x0 > box.x1 + room || other.x1 < box.x0 - room || other.y0 > box.y1 + room || other.y1 < box.y0 - room) {
                continue;
            }
            for (size_t k = 0; k < line[i].size(); ++k) {  // points, and the middles between them
                const LinePicture::Point& p = line[i][k];
                const LinePicture::Point& q = line[i][k > 0 ? k - 1 : 0];
                for (const LinePicture::Point& at : {p, LinePicture::Point{(p.x + q.x) / 2, (p.y + q.y) / 2}}) {
                    if (at.x > box.x0 - room && at.x < box.x1 + room && at.y > box.y0 - room && at.y < box.y1 + room) {
                        return false;
                    }
                }
            }
        }
        return true;
    };
    std::vector<Mark> dots;
    for (size_t i = 0; i < line.size(); ++i) {
        const Box& box = boxes[i];
        const double wide = box.x1 - box.x0, high = box.y1 - box.y0;
        const bool isDot = wide < 0.5 * height && high < 0.9 * height;
        const bool isBar = !isDot && wide < 1.5 * height && high < 0.4 * wide;
        if (line[i].empty() || !(isDot || isBar) || box.y1 > small.top + 0.35 * height || box.y0 < small.top - 2 * height || !isFree(i)) {
            continue;
        }
        dots.push_back({box.x0, box.x1, (box.y0 + box.y1) / 2, isBar || (wide > 0.3 * height && high < 0.4 * wide)});
    }
    if (dots.empty()) {
        return;
    }
    const auto each = [&](const QString& signs, auto function) {
        for (LineReader::Word& word : words) {
            for (qsizetype i = 0; i < word.characters.size(); ++i) {
                if (signs.contains(word.characters[i].text)) {
                    function(word, word.characters[i]);
                }
            }
        }
    };
    each(QStringLiteral("ij\"'äöüÄÖÜ:;"), [&](const LineReader::Word&, const LineReader::Character& own) {
        for (int n = QStringLiteral("ij':;").contains(own.text) ? 1 : 2; n > 0; --n) {
            Mark* best = nullptr;
            const double middle = (own.from + own.to) / 2;
            for (Mark& dot : dots) {
                if (!dot.taken && std::abs(dot.x() - middle) < 0.8 * height && (!best || std::abs(dot.x() - middle) < std::abs(best->x() - middle))) {
                    best = &dot;
                }
            }
            if (best) {
                best->taken = true;
            }
        }
    });
    each(QStringLiteral("aouAOU"), [&](LineReader::Word& word, LineReader::Character& own) {
        const double slack = 0.25 * height;
        std::vector<Mark*> above;
        for (Mark& dot : dots) {
            if (!dot.taken && dot.x() > own.from - slack && dot.x() < own.to + slack) {
                above.push_back(&dot);
            }
        }
        const auto areDots = [&] {
            const double apart = std::abs(above[0]->x() - above[1]->x());
            return !above[0]->isBar && !above[1]->isBar && apart > 0.1 * height && apart < 1.3 * height && std::abs(above[0]->y - above[1]->y) < 0.5 * height;
        };
        if (own.mayHaveDots && ((above.size() == 1 && above[0]->isBar && above[0]->y < small.top + 0.3 * height) || (above.size() == 2 && areDots()))) {
            for (Mark* mark : above) {
                mark->taken = true;
            }
            static const QString plain = QStringLiteral("aouAOU"), dotted = QStringLiteral("äöüÄÖÜ");
            const QString before = word.text;
            own.text = dotted[plain.indexOf(own.text)];
            word.text.clear();
            for (const LineReader::Character& character : std::as_const(word.characters)) {
                word.text += character.text;
            }
            word.others.removeAll(word.text);
            word.others.prepend(before);
        }
    });
}

QVector<LineReader::Word> LineReader::read(const std::vector<LinePicture::Stroke>& line)
{
    QVector<Word> words;
    const std::vector<LinePicture> pictures = LinePicture::of(line);
    if (pictures.empty() || !load()) {
        return words;
    }
    m_stopped = false;
    std::vector<Reading> readings;
    for (const LinePicture& picture : pictures) {
        std::vector<LinePicture::Stroke> own;
        for (const int i : picture.strokes) {
            own.push_back(line[size_t(i)]);
        }
        for (Reading& reading : look(own, picture)) {
            readings.push_back(std::move(reading));
        }
        if (m_failed || m_stopped) {
            return {};
        }
    }
    useWords(readings);
    for (Reading& reading : readings) {
        findPlaces(reading);
        int from = 0;
        bool space = !words.isEmpty();
        const auto textSize = [](const Reading& all, int first, int end) {
            qsizetype size = 0;
            for (int i = first; i < end; ++i) {
                size += all.signs[i].text.size();
            }
            return size;
        };
        const auto finish = [&](int to) {
            if (to > from) {
                Word word;
                word.apart = std::exchange(space, false);
                for (int i = from; i < to; ++i) {
                    word.characters.append(reading.signs[i]);
                    word.text += reading.signs[i].text;
                    word.sure = std::min(word.sure, reading.signs[i].sure);
                }
                const auto known = std::find_if(reading.words.begin(), reading.words.end(), [&](const LineWords::Word& own) { return own.from >= from && own.to <= to; });
                if (known != reading.words.end()) {
                    const QString before = word.text.left(textSize(reading, from, known->from)), after = word.text.mid(textSize(reading, from, known->to));
                    for (const QString& other : std::as_const(known->others)) {
                        word.others.append(before + other + after);
                    }
                    word.others.removeAll(word.text);
                }
                if (word.others.isEmpty() && word.sure < 0.99) {
                    word.others = others(reading, from, to);
                }
                words.append(word);
            }
            from = to;
        };
        for (int i = 0; i < reading.signs.size(); ++i) {
            const QString& text = reading.signs[i].text;
            if (text == QLatin1String(" ")) {
                finish(i);
                from = i + 1;
                space = !words.isEmpty();
            } else if (isCjkLikeChar(text[0])) {
                finish(i);
                finish(i + 1);
            }
        }
        finish(int(reading.signs.size()));
    }
    addDots(words, line);
    return words;
}
