// ============================================================================
// WaylandPresentation - see WaylandPresentation.h
// ============================================================================

#include "WaylandPresentation.h"

#include <QGuiApplication>
#include <QWindow>
#include <QtGui/qguiapplication_platform.h>
#include <qpa/qplatformnativeinterface.h>

#include <wayland-client.h>
#include "presentation-time-client-protocol.h"

#include <algorithm>
#include <ctime>
#include <vector>

struct WaylandPresentation::Impl {
    struct Pending {
        Impl* impl;
        qint64 tag;
        struct wp_presentation_feedback* feedback;
    };

    WaylandPresentation* q = nullptr;
    wl_display* display = nullptr;
    wl_event_queue* queue = nullptr;
    wl_surface* surface = nullptr;
    wp_presentation* presentation = nullptr;
    qint64 clockId = -1;
    std::vector<Pending*> pending;

    void finish(Pending* p, const Result& r)
    {
        q->m_results.append(r);
        --q->m_pending;
        wp_presentation_feedback_destroy(p->feedback);
        pending.erase(std::find(pending.begin(), pending.end(), p));
        delete p;
    }

    static void syncOutput(void*, struct wp_presentation_feedback*, wl_output*) {}

    static void presented(void* data, struct wp_presentation_feedback*, uint32_t secHi, uint32_t secLo,
                          uint32_t nsec, uint32_t refresh, uint32_t, uint32_t, uint32_t flags)
    {
        auto* p = static_cast<Pending*>(data);
        Result r;
        r.tag = p->tag;
        r.presented = true;
        const qint64 sec = (static_cast<qint64>(secHi) << 32) | secLo;
        r.presentNs = sec * 1000000000LL + nsec;
        r.refreshNs = refresh;
        r.flags = flags;
        p->impl->finish(p, r);
    }

    static void discarded(void* data, struct wp_presentation_feedback*)
    {
        auto* p = static_cast<Pending*>(data);
        Result r;
        r.tag = p->tag;
        p->impl->finish(p, r);
    }

    static constexpr wp_presentation_feedback_listener kFeedbackListener = {
        syncOutput, presented, discarded};

    static void clockIdEvent(void* data, wp_presentation*, uint32_t clk)
    {
        static_cast<Impl*>(data)->clockId = clk;
    }
    static constexpr wp_presentation_listener kPresentationListener = {clockIdEvent};

    static void global(void* data, wl_registry* registry, uint32_t name, const char* iface, uint32_t)
    {
        auto* self = static_cast<Impl*>(data);
        if (qstrcmp(iface, wp_presentation_interface.name) == 0 && !self->presentation) {
            self->presentation = static_cast<wp_presentation*>(
                wl_registry_bind(registry, name, &wp_presentation_interface, 1));
            wp_presentation_add_listener(self->presentation, &kPresentationListener, self);
        }
    }
    static void globalRemove(void*, wl_registry*, uint32_t) {}
    static constexpr wl_registry_listener kRegistryListener = {global, globalRemove};
};

std::unique_ptr<WaylandPresentation> WaylandPresentation::create(QWindow* window)
{
    if (!window || !QGuiApplication::platformName().startsWith(QLatin1String("wayland"))) {
        return nullptr;
    }
    auto* app = qGuiApp->nativeInterface<QNativeInterface::QWaylandApplication>();
    QPlatformNativeInterface* native = QGuiApplication::platformNativeInterface();
    if (!app || !native || !window->handle()) {
        return nullptr;
    }
    std::unique_ptr<WaylandPresentation> self(new WaylandPresentation);
    self->d = std::make_unique<Impl>();
    Impl* d = self->d.get();
    d->q = self.get();
    d->display = app->display();
    d->surface = static_cast<wl_surface*>(native->nativeResourceForWindow("surface", window));
    if (!d->display || !d->surface) {
        return nullptr;
    }

    // Everything of ours goes on a private queue.
    d->queue = wl_display_create_queue(d->display);
    auto* wrapper = static_cast<wl_display*>(wl_proxy_create_wrapper(d->display));
    wl_proxy_set_queue(reinterpret_cast<wl_proxy*>(wrapper), d->queue);
    wl_registry* registry = wl_display_get_registry(wrapper);
    wl_proxy_wrapper_destroy(wrapper);
    wl_registry_add_listener(registry, &Impl::kRegistryListener, d);
    wl_display_roundtrip_queue(d->display, d->queue);  // globals
    wl_display_roundtrip_queue(d->display, d->queue);  // clock_id
    wl_registry_destroy(registry);

    if (!d->presentation || d->clockId != CLOCK_MONOTONIC) {
        return nullptr;  // the destructor cleans up
    }
    return self;
}

WaylandPresentation::~WaylandPresentation()
{
    if (!d) {
        return;
    }
    for (Impl::Pending* p : d->pending) {
        wp_presentation_feedback_destroy(p->feedback);
        delete p;
    }
    if (d->presentation) {
        wp_presentation_destroy(d->presentation);
    }
    if (d->queue) {
        wl_display_flush(d->display);
        wl_event_queue_destroy(d->queue);
    }
}

void WaylandPresentation::request(qint64 tag)
{
    auto* p = new Impl::Pending{d.get(), tag, wp_presentation_feedback(d->presentation, d->surface)};
    wp_presentation_feedback_add_listener(p->feedback, &Impl::kFeedbackListener, p);
    d->pending.push_back(p);
    ++m_pending;
}

void WaylandPresentation::dispatch()
{
    wl_display_dispatch_queue_pending(d->display, d->queue);
}

QVector<WaylandPresentation::Result> WaylandPresentation::take()
{
    QVector<Result> out;
    out.swap(m_results);
    return out;
}
