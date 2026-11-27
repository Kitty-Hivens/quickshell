#pragma once

#include <cstdint>

#include <qtclasshelpermacros.h>
#include <qwayland-hyprland-toplevel-export-v1.h>
#include <wayland-client-protocol.h>

#include "../../toplevel/wlr_toplevel.hpp"
#include "../manager.hpp"

namespace qs::wayland::screencopy::hyprland {

class HyprlandScreencopyManager;
class HyprlandScreencopyContext;

// One frame asked of the compositor, kept apart from its context so it can outlive it.
//
// Hyprland does not create the frame at all when the window is gone by the time the request
// arrives, and any later request on that frame is a protocol error that ends the connection.
// A frame the compositor has not answered yet is therefore let go only after a roundtrip has
// shown whether it exists: answered by then, it is destroyed, otherwise it is only forgotten.
class HyprlandScreencopyFrame: public QtWayland::hyprland_toplevel_export_frame_v1 {
public:
	HyprlandScreencopyFrame(
	    HyprlandScreencopyContext* context,
	    ::hyprland_toplevel_export_frame_v1* frame
	);

	~HyprlandScreencopyFrame() override = default;
	Q_DISABLE_COPY_MOVE(HyprlandScreencopyFrame);

	// Ends the frame and deletes this object, at once or once the compositor has caught up.
	// Nothing reaches the context after this.
	void release();

protected:
	// clang-format off
	void hyprland_toplevel_export_frame_v1_buffer(uint32_t format, uint32_t width, uint32_t height, uint32_t stride) override;
	void hyprland_toplevel_export_frame_v1_linux_dmabuf(uint32_t format, uint32_t width, uint32_t height) override;
	void hyprland_toplevel_export_frame_v1_flags(uint32_t flags) override;
	void hyprland_toplevel_export_frame_v1_damage(uint32_t x, uint32_t y, uint32_t width, uint32_t height) override;
	void hyprland_toplevel_export_frame_v1_buffer_done() override;
	void hyprland_toplevel_export_frame_v1_ready(uint32_t tvSecHi, uint32_t tvSecLo, uint32_t tvNsec) override;
	void hyprland_toplevel_export_frame_v1_failed() override;
	// clang-format on

private:
	static void onSynced(void* data, wl_callback* callback, uint32_t serial);
	static const wl_callback_listener SYNC_LISTENER;

	HyprlandScreencopyContext* context;
	bool answered = false;
};

class HyprlandScreencopyContext: public ScreencopyContext {
public:
	explicit HyprlandScreencopyContext(
	    HyprlandScreencopyManager* manager,
	    toplevel::wlr::ToplevelHandle* handle,
	    bool paintCursors
	);

	~HyprlandScreencopyContext() override;
	Q_DISABLE_COPY_MOVE(HyprlandScreencopyContext);

	void captureFrame() override;

private slots:
	void onToplevelDestroyed();

private:
	friend class HyprlandScreencopyFrame;

	void onBuffer(uint32_t format, uint32_t width, uint32_t height);
	void onDmabuf(uint32_t format, uint32_t width, uint32_t height);
	void onFlags(uint32_t flags);
	void onBufferDone();
	void onReady();
	void onFailed();
	void dropFrame();

	HyprlandScreencopyManager* manager;
	HyprlandScreencopyFrame* frame = nullptr;
	buffer::WlBufferRequest request;
	bool copiedFirstFrame = false;

	toplevel::wlr::ToplevelHandle* handle;
	bool paintCursors;
};

} // namespace qs::wayland::screencopy::hyprland
