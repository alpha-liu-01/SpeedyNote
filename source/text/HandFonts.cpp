#include "HandFonts.h"

#include <QFontDatabase>

#include <mutex>

namespace {

const QLatin1String kLetters("Caveat"), kSigns("Yozai");

} // namespace

QString HandFonts::family() { return kLetters; }

void HandFonts::load()
{
    static std::once_flag once;
    std::call_once(once, [] {
        for (const char* file : {":/fonts/Caveat.ttf", ":/fonts/Yozai.ttf"}) {
            if (QFontDatabase::addApplicationFont(QLatin1String(file)) < 0) {
                qWarning("The font %s can't be read", file);
            }
        }
    });
}

QStringList HandFonts::families(const QString& font)
{
    if (font != kLetters) {
        return {font};
    }
    load();
    return {font, kSigns};
}
