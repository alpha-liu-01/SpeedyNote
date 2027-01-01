// ============================================================================
// QuickTheme - Implementation, and the pictures of the new UI
// ============================================================================

#include "QuickTheme.h"

#include "../../app/Settings.h"
#include "../../platform/PlatformServices.h"
#include "../../theme/ThemeIcons.h"

#include <QElapsedTimer>
#include <QFile>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QImageReader>
#include <QPainter>
#include <QQmlEngine>
#include <QQuickImageProvider>
#include <QSvgRenderer>
#include <QThread>

namespace {

/// In the GUI thread: icons are small, and one that comes a frame later flickers.
class Icons final : public QQuickImageProvider {
public:
    Icons() : QQuickImageProvider(QQuickImageProvider::Image) {}

    QImage requestImage(const QString& id, QSize* size, const QSize& wanted) override
    {
        const QStringList part = id.split(QLatin1Char('/'));  // number, name, colour, "on"
        const Style& style = ThemeManager::instance().style();
        const int side = wanted.isEmpty() ? 48 : qMin(wanted.width(), 512);
        const bool filled = part.size() > 3;
        const QColor color(QLatin1Char('#') + part.value(2));
        QImage icon;
        for (const QString& symbol : style.symbols(part.value(1), filled)) {
            icon = icon.isNull() ? PlatformServices::instance().symbol(symbol, color, side) : icon;
        }
        icon = icon.isNull() ? ThemeIcons::draw(style.iconFile(part.value(1), filled), color, side) : icon;
        if (icon.isNull()) {
            qWarning() << "No icon" << part.value(1);
            icon = QImage(side, side, QImage::Format_ARGB32_Premultiplied);
            icon.fill(Qt::transparent);
        }
        *size = icon.size();
        return icon;
    }
};

/// image://cover/<corner in thousandths of the width>/<kind>/<version>/<file in Base64>: a notebook in the
/// launcher, in the background. Rounded here, because Qt Quick clips only to rectangles.
/// One after the other with a pause between: each has to be brought to the GPU, and several
/// in one frame make it late on slow tablets.
class Covers final : public QQuickImageProvider {
public:
    Covers() : QQuickImageProvider(QQuickImageProvider::Image, ForceAsynchronousImageLoading) {}

    QImage requestImage(const QString& id, QSize* size, const QSize& wanted) override
    {
        const QStringList part = id.split(QLatin1Char('/'));
        QSize px = wanted.isEmpty() ? QSize(300, 336) : wanted.boundedTo(QSize(2000, 2000));
        QImage picture;
        if (const QString file = QString::fromUtf8(
                QByteArray::fromBase64(part.value(3).toLatin1(), QByteArray::Base64UrlEncoding)); !file.isEmpty()) {
            QImageReader reader(file);
            const QSize full = reader.size();
            if (full.isValid()) {
                // Not larger than the file: that would only be more to bring to the GPU
                const qreal larger = qMin(qreal(px.width()) / full.width(), qreal(px.height()) / full.height());
                if (larger > 1.0) {
                    px = (QSizeF(px) / larger).toSize();
                }
                reader.setScaledSize(full.scaled(px, Qt::KeepAspectRatioByExpanding));
                picture = reader.read();
            }
        }
        QImage cover(px, QImage::Format_ARGB32_Premultiplied);
        cover.fill(Qt::transparent);
        if (!picture.isNull()) {
            // From the top, as that is where a page begins; a canvas from its middle
            const bool canvas = part.value(1) == QLatin1String("canvas");
            QPainter painter(&cover);
            painter.setRenderHint(QPainter::Antialiasing);
            painter.setPen(Qt::NoPen);
            painter.setBrush(QBrush(picture));
            painter.setBrushOrigin((px.width() - picture.width()) / 2,
                                   canvas ? (px.height() - picture.height()) / 2 : 0);
            const qreal corner = qBound(0, part.value(0).toInt(), 500) * px.width() / 1000.0;
            painter.drawRoundedRect(QRectF(QPointF(), QSizeF(px)), corner, corner);
        }
        *size = px;
        if (m_last.isValid() && m_last.elapsed() < kPauseMs) {
            QThread::msleep(kPauseMs - m_last.elapsed());
        }
        m_last.start();
        return cover;
    }

private:
    static constexpr int kPauseMs = 8;
    QElapsedTimer m_last;  // only the thread that reads pictures asks
};

/// The pens at the edge, which are the same in every style: image://pen/<number>/<shape>/<rrggbb>[/dark]
class Pens final : public QQuickImageProvider {
public:
    Pens() : QQuickImageProvider(QQuickImageProvider::Image) {}

    QImage requestImage(const QString& id, QSize* size, const QSize& wanted) override
    {
        const QStringList part = id.split(QLatin1Char('/'));
        const bool dark = part.size() > 3;
        QFile file(QStringLiteral(":/quick/ui/pens/%1.svg").arg(part.value(1)));
        QByteArray svg = file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
        svg.replace("#body", dark ? "#4d5358" : "#dfe2e5");
        svg.replace("#shine", dark ? "#5c636a" : "#f4f5f6");
        svg.replace("#neck", dark ? "#8a9299" : "#b4babf");
        QImage pen(wanted.isEmpty() ? QSize(96, 32) : wanted.boundedTo(QSize(960, 960)), QImage::Format_ARGB32_Premultiplied);
        pen.fill(Qt::transparent);
        QSvgRenderer renderer(ThemeIcons::shapes(svg, QColor(QLatin1Char('#') + part.value(2))));
        renderer.setAspectRatioMode(Qt::KeepAspectRatio);
        QPainter painter(&pen);
        renderer.render(&painter);
        *size = pen.size();
        return pen;
    }
};

} // namespace

QuickTheme::QuickTheme(QObject* parent)
    : QObject(parent)
{
    findFonts();
    connect(&theme(), &ThemeManager::changed, this, [this] {
        ++m_number;
        findFonts();
        emit changed();
    });
}

void QuickTheme::addPictures(QQmlEngine& engine)
{
    engine.addImageProvider(QStringLiteral("icon"), new Icons);
    engine.addImageProvider(QStringLiteral("cover"), new Covers);
    engine.addImageProvider(QStringLiteral("pen"), new Pens);
}

QString QuickTheme::look() const
{
    switch (theme().look()) {
    case ThemeManager::Look::Light:
        return QStringLiteral("light");
    case ThemeManager::Look::Dark:
        return QStringLiteral("dark");
    case ThemeManager::Look::System:
        break;
    }
    return QStringLiteral("system");
}

void QuickTheme::setLook(const QString& look)
{
    ThemeManager::setLook(look == QLatin1String("light")  ? ThemeManager::Look::Light
                          : look == QLatin1String("dark") ? ThemeManager::Look::Dark
                                                          : ThemeManager::Look::System);
    emit changed();  // what is chosen, even if nothing looks different
}

QString QuickTheme::knob() const
{
    switch (now().knob()) {
    case Style::Knob::Small:
        return QStringLiteral("small");
    case Style::Knob::Growing:
        return QStringLiteral("growing");
    case Style::Knob::Full:
        break;
    }
    return QStringLiteral("full");
}

void QuickTheme::findFonts()
{
    for (const bool strong : {false, true}) {
        for (const bool large : {false, true}) {
            QStringList& found = m_fonts[strong][large];
            found = QGuiApplication::font().families();
            for (const QString& family : now().fonts(strong, large)) {
                if (QFontDatabase::hasFamily(family)) {
                    found.prepend(family);
                    break;
                }
            }
            found.removeDuplicates();
        }
    }
}

QFont QuickTheme::font(int size, int weight) const
{
    QFont font = QGuiApplication::font();
    font.setFamilies(m_fonts[weight > 500][size >= large()]);
    font.setStyleName(QString());  // would win over the weight
    font.setPixelSize(size);
    font.setWeight(QFont::Weight(weight));
    return font;
}

QVariantList QuickTheme::styles() const
{
    QVariantList all;
    for (const QString& id : Style::available()) {
        const Style style = Style::load(id).withScheme(theme().scheme());
        const auto color = [&](Style::Role role) { return style.color(role, dark()); };
        all += QVariantMap{{QStringLiteral("id"), id},
                           {QStringLiteral("name"), style.name()},
                           {QStringLiteral("around"), color(Style::Role::Around)},
                           {QStringLiteral("bar"), color(Style::Role::Bar)},
                           {QStringLiteral("surface"), color(Style::Role::Surface)},
                           {QStringLiteral("outline"), color(Style::Role::Outline)},
                           {QStringLiteral("chosen"), color(Style::Role::Chosen)},
                           {QStringLiteral("dim"), color(Style::Role::Dim)},
                           {QStringLiteral("accent"), color(Style::Role::Accent)},
                           {QStringLiteral("tray"), style.corner(Style::Corner::Tray)},
                           {QStringLiteral("button"), style.corner(Style::Corner::Button)},
                           {QStringLiteral("tab"), style.corner(Style::Corner::Tab)},
                           {QStringLiteral("joinedTabs"), style.joinedTabs()},
                           {QStringLiteral("outlined"), style.outlines()}};
    }
    return all;
}

void QuickTheme::useStyle(const QString& id)
{
    Settings::set(Option::style, id);
}
