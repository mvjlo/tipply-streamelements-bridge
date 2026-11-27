#include "dock.hpp"

#include <obs-frontend-api.h>
#include <obs-module.h>

OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE("tipply-streamelements-bridge", "pl-PL")

static TipplyDock *g_dock = nullptr;

bool obs_module_load(void)
{
	auto *main_win = static_cast<QWidget *>(obs_frontend_get_main_window());
	g_dock = new TipplyDock(main_win);
	obs_frontend_add_dock_by_id("tipply_streamelements_bridge_dock", "Tipply -> StreamElements", g_dock);
	blog(LOG_INFO, "[tipply-streamelements-bridge] plugin loaded (by mvjlo)");
	return true;
}

void obs_module_unload(void)
{
	obs_frontend_remove_dock("tipply_streamelements_bridge_dock");
	g_dock = nullptr;
	blog(LOG_INFO, "[tipply-streamelements-bridge] plugin unloaded");
}
