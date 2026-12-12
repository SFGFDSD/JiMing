/* A GStreamer sink, discovered by autoaudiosink. WebKit can use an ordinary
 * media graph without an extra audio server or any host forwarding. */
#include <gst/base/gstbasesink.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include "jm.h"
#define PACKAGE "jiming"

typedef struct {
    GstBaseSink parent;
    int fd;
    guint64 count;
} JmSink;

typedef struct {
    GstBaseSinkClass parent;
} JmSinkClass;
G_DEFINE_TYPE(JmSink, jm_sink, GST_TYPE_BASE_SINK)

static gboolean start(GstBaseSink *s) {
    JmSink *j = (JmSink *)s;
    j->fd = open("/dev/pcm", O_WRONLY | O_CLOEXEC);
    j->count = 0;
    return j->fd >= 0;
}

static gboolean stop(GstBaseSink *s) {
    JmSink *j = (JmSink *)s;
    if (j->fd >= 0)
        close(j->fd);
    j->fd = -1;
    return TRUE;
}

static GstFlowReturn render(GstBaseSink *s, GstBuffer *b) {
    JmSink *j = (JmSink *)s;
    GstMapInfo m;
    if (!gst_buffer_map(b, &m, GST_MAP_READ))
        return GST_FLOW_ERROR;
    gsize off = 0;
    while (off < m.size) {
        ssize_t k = write(j->fd, m.data + off, m.size - off);
        if (k < 0 && errno == EINTR)
            continue;
        if (k <= 0)
            break;
        off += k;
    }
    if (!j->count)
        g_printerr("[PCM] GStreamer -> AC97 : S16LE / 48000 / stereo\n");
    j->count += off;
    gsize total = m.size;
    gst_buffer_unmap(b, &m);
    return off == total ? GST_FLOW_OK : GST_FLOW_ERROR;
}

static void jm_sink_init(JmSink *s) {
    s->fd = -1;
    gst_base_sink_set_sync(GST_BASE_SINK(s), TRUE);
    gst_base_sink_set_max_lateness(GST_BASE_SINK(s), -1);
}

static void jm_sink_class_init(JmSinkClass *k) {
    GstBaseSinkClass *b = GST_BASE_SINK_CLASS(k);
    b->start = start;
    b->stop = stop;
    b->render = render;
    GstElementClass *e = GST_ELEMENT_CLASS(k);
    static GstStaticPadTemplate pad = GST_STATIC_PAD_TEMPLATE(
        "sink", GST_PAD_SINK, GST_PAD_ALWAYS,
        GST_STATIC_CAPS("audio/x-raw,format=S16LE,channels=2,rate=48000,layout=interleaved"));
    gst_element_class_set_static_metadata(e, "JiMing PCM output", "Sink/Audio", "Native AC97 output",
                                          "JiMing");
    gst_element_class_add_static_pad_template(e, &pad);
}

static gboolean load(GstPlugin *p) {
    return gst_element_register(p, "jimingpcmsink", GST_RANK_PRIMARY + 128, jm_sink_get_type());
}
GST_PLUGIN_DEFINE(GST_VERSION_MAJOR, GST_VERSION_MINOR, jiming, "JiMing native PCM output", load, "1.0",
                  "LGPL", PACKAGE, "https://gstreamer.freedesktop.org/")
