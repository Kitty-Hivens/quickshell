#include "hyprland_screencopy.hpp"
#include <cstdint>

#include <private/qwaylanddisplay_p.h>
#include <private/qwaylandintegration_p.h>
#include <qlogging.h>
#include <qloggingcategory.h>
#include <qobject.h>
#include <qtmetamacros.h>
#include <qwaylandclientextension.h>
#include <wayland-client-core.h>
#include <wayland-client-protocol.h>
#include <wayland-hyprland-toplevel-export-v1-client-protocol.h>

#include "../../../core/logcat.hpp"
#include "../../toplevel/wlr_toplevel.hpp"
#include "../manager.hpp"
#include "hyprland_screencopy_p.hpp"

namespace qs::wayland::screencopy::hyprland {

namespace {
QS_LOGGING_CATEGORY(logScreencopy, "quickshell.wayland.screencopy.hyprland", QtWarningMsg);
}

HyprlandScreencopyManager::HyprlandScreencopyManager(): QWaylandClientExtensionTemplate(2) {
	this->initialize();
}

HyprlandScreencopyManager* HyprlandScreencopyManager::instance() {
	static auto* instance = new HyprlandScreencopyManager();
	return instance;
}

ScreencopyContext* HyprlandScreencopyManager::captureToplevel(
    toplevel::wlr::ToplevelHandle* handle,
    bool paintCursors
) {
	return new HyprlandScreencopyContext(this, handle, paintCursors);
}

const wl_callback_listener HyprlandScreencopyFrame::SYNC_LISTENER = {
    .done = &HyprlandScreencopyFrame::onSynced,
};

HyprlandScreencopyFrame::HyprlandScreencopyFrame(
    HyprlandScreencopyContext* context,
    ::hyprland_toplevel_export_frame_v1* frame
)
    : QtWayland::hyprland_toplevel_export_frame_v1(frame)
    , context(context) {}

void HyprlandScreencopyFrame::release() {
	this->context = nullptr;

	if (this->answered) {
		this->destroy();
		delete this;
		return;
	}

	// Events of a frame that exists come before the reply to a sync sent after it.
	auto* display = QtWaylandClient::QWaylandIntegration::instance()->display()->wl_display();
	wl_callback_add_listener(wl_display_sync(display), &SYNC_LISTENER, this);
}

void HyprlandScreencopyFrame::onSynced(void* data, wl_callback* callback, uint32_t /*serial*/) {
	wl_callback_destroy(callback);
	auto* self = static_cast<HyprlandScreencopyFrame*>(data);

	if (self->answered) {
		self->destroy();
	} else {
		qCDebug(logScreencopy) << "Compositor never created frame" << self->object()
		                       << "for a toplevel that went away. Forgetting it.";
		wl_proxy_destroy(reinterpret_cast<wl_proxy*>(self->object())); // NOLINT
	}

	delete self;
}

void HyprlandScreencopyFrame::hyprland_toplevel_export_frame_v1_buffer(
    uint32_t format,
    uint32_t width,
    uint32_t height,
    uint32_t /*stride*/
) {
	this->answered = true;
	if (this->context) this->context->onBuffer(format, width, height);
}

void HyprlandScreencopyFrame::hyprland_toplevel_export_frame_v1_linux_dmabuf(
    uint32_t format,
    uint32_t width,
    uint32_t height
) {
	this->answered = true;
	if (this->context) this->context->onDmabuf(format, width, height);
}

void HyprlandScreencopyFrame::hyprland_toplevel_export_frame_v1_flags(uint32_t flags) {
	this->answered = true;
	if (this->context) this->context->onFlags(flags);
}

void HyprlandScreencopyFrame::hyprland_toplevel_export_frame_v1_damage(
    uint32_t /*x*/,
    uint32_t /*y*/,
    uint32_t /*width*/,
    uint32_t /*height*/
) {
	this->answered = true;
}

void HyprlandScreencopyFrame::hyprland_toplevel_export_frame_v1_buffer_done() {
	this->answered = true;
	if (this->context) this->context->onBufferDone();
}

void HyprlandScreencopyFrame::hyprland_toplevel_export_frame_v1_ready(
    uint32_t /*tvSecHi*/,
    uint32_t /*tvSecLo*/,
    uint32_t /*tvNsec*/
) {
	this->answered = true;
	if (this->context) this->context->onReady();
}

void HyprlandScreencopyFrame::hyprland_toplevel_export_frame_v1_failed() {
	this->answered = true;
	if (this->context) this->context->onFailed();
}

HyprlandScreencopyContext::HyprlandScreencopyContext(
    HyprlandScreencopyManager* manager,
    toplevel::wlr::ToplevelHandle* handle,
    bool paintCursors
)
    : manager(manager)
    , handle(handle)
    , paintCursors(paintCursors) {
	QObject::connect(
	    handle,
	    &QObject::destroyed,
	    this,
	    &HyprlandScreencopyContext::onToplevelDestroyed
	);
}

HyprlandScreencopyContext::~HyprlandScreencopyContext() { this->dropFrame(); }

void HyprlandScreencopyContext::dropFrame() {
	if (!this->frame) return;
	auto* frame = this->frame;
	this->frame = nullptr;
	frame->release();
}

void HyprlandScreencopyContext::onToplevelDestroyed() {
	qCWarning(logScreencopy) << "Toplevel destroyed while recording. Stopping" << this;
	this->dropFrame();
	emit this->stopped();
}

void HyprlandScreencopyContext::captureFrame() {
	if (this->frame) return;
	// Closed already, which leaves the handle without an object to name the toplevel by.
	if (!this->handle->object()) return;

	this->request.reset();

	this->frame = new HyprlandScreencopyFrame(
	    this,
	    this->manager->capture_toplevel_with_wlr_toplevel_handle(
	        this->paintCursors ? 1 : 0,
	        this->handle->object()
	    )
	);
}

void HyprlandScreencopyContext::onBuffer(uint32_t format, uint32_t width, uint32_t height) {
	// While different sizes can technically be requested, that would be insane.
	this->request.width = width;
	this->request.height = height;
	this->request.shm.formats.push(format);
}

void HyprlandScreencopyContext::onDmabuf(uint32_t format, uint32_t width, uint32_t height) {
	// While different sizes can technically be requested, that would be insane.
	this->request.width = width;
	this->request.height = height;
	this->request.dmabuf.formats.push(format);
}

void HyprlandScreencopyContext::onFlags(uint32_t flags) {
	if (flags & HYPRLAND_TOPLEVEL_EXPORT_FRAME_V1_FLAGS_Y_INVERT) {
		this->mSwapchain.backbuffer()->transform = buffer::WlBufferTransform::Flipped180;
	}
}

void HyprlandScreencopyContext::onBufferDone() {
	auto* backbuffer = this->mSwapchain.createBackbuffer(this->request);

	if (!backbuffer || !backbuffer->buffer()) {
		qCWarning(logScreencopy) << "Backbuffer creation failed for screencopy. Skipping frame.";

		// Try again. This will be spammy if the compositor continuously sends bad frames.
		this->dropFrame();
		this->captureFrame();
		return;
	}

	this->frame->copy(backbuffer->buffer(), this->copiedFirstFrame ? 0 : 1);
}

void HyprlandScreencopyContext::onReady() {
	this->dropFrame();
	this->copiedFirstFrame = true;
	this->mSwapchain.swapBuffers();
	emit this->frameCaptured();
}

void HyprlandScreencopyContext::onFailed() {
	qCWarning(logScreencopy) << "Ending recording due to screencopy failure for" << this;
	emit this->stopped();
}

} // namespace qs::wayland::screencopy::hyprland
