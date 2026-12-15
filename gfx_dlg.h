// XIE pixel dialogs: boot splash, log on, shut down, restart / shutdown screens.
#ifndef GFX_DLG_H
#define GFX_DLG_H
extern char gdlg_user[16];        // user name typed at the log on screen (default "Aaron")
int  gdlg_shutdown(int initial);  // modal dialog. initial = pre-selected choice (0 shut down, 1 restart). Returns 0 shut down, 1 restart, -1 cancel
void gdlg_restart_screen();       // "Restarting XIE..." then reboot_now() (never returns)
void gdlg_shutdown_screen();      // "XIE is shutting down..." then black "safe to turn off" then power_off() (never returns)
void gdlg_boot_splash();          // replaces run_boot_animation: splash + disk_init / disk_load / settings_load
void gdlg_logon();                // "Log On to XIE" screen; returns when the user logs on (Shut Down... never returns if chosen)
#endif
