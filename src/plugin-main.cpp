#include "dock.hpp"

#include <QPointer>
#include <obs-frontend-api.h>
#include <obs-module.h>

OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE("tipply-streamelements-bridge", "pl-PL")

MODULE_EXPORT const char *obs_module_name(void)
{
	return "Tipply -> StreamElements Bridge";
}

MODULE_EXPORT const char *obs_module_description(void)
{
	return "Przekazuje donejty z Tipply.pl do StreamElements.";
}

static QPointer<TipplyDock> g_dock;

static void on_frontend_event(enum obs_frontend_event event, void *)
{
	if (!g_dock)
		return;
	if (event == OBS_FRONTEND_EVENT_FINISHED_LOADING) {
		g_dock->start_if_configured();
	} else if (event == OBS_FRONTEND_EVENT_EXIT) {
		g_dock->stop_bridge();
	}
}

bool obs_module_load(void)
{
	auto *main_win = static_cast<QWidget *>(obs_frontend_get_main_window());
	g_dock = new TipplyDock(main_win);
	if (!obs_frontend_add_dock_by_id("tipply_streamelements_bridge_dock", "Tipply -> StreamElements", g_dock)) {
		blog(LOG_ERROR, "[tipply-streamelements-bridge] failed to register dock");
		delete g_dock.data();
		g_dock = nullptr;
		return false;
	}
	obs_frontend_add_event_callback(on_frontend_event, nullptr);
	blog(LOG_INFO, "[tipply-streamelements-bridge] plugin loaded (by mvjlo)");
	return true;
}

void obs_module_unload(void)
{
	obs_frontend_remove_event_callback(on_frontend_event, nullptr);
	if (g_dock) {
		g_dock->stop_bridge();
		obs_frontend_remove_dock("tipply_streamelements_bridge_dock");
		g_dock = nullptr;
	}
	blog(LOG_INFO, "[tipply-streamelements-bridge] plugin unloaded");
}
