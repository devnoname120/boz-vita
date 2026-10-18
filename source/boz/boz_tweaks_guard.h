#ifndef BOZ_TWEAKS_GUARD_H
#define BOZ_TWEAKS_GUARD_H

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Detect and permanently disable the obsolete boz_tweaks.suprx plugin.
 *
 * taiHEN starts user plugins before main(), so a process in which the plugin
 * was detected must never continue into the BOZ runtime. This function stops
 * the plugin, comments out its taiHEN config entries, shows an explanatory
 * dialog, and exits the process. The plugin file itself is never changed. It
 * returns only when the plugin is not loaded.
 */
void boz_tweaks_guard_block_if_loaded(void);

#ifdef __cplusplus
}
#endif

#endif
