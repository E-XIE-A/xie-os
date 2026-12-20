// The "security status" numbers the Assistant reports. The kernel sets them at start-up (kernel.cpp); the Assistant (ring 3) gets a copy through UAS_SYS.
#include "gfx_assist.h"
AssistSecurity g_security = { 1, 0, 0, 0, 0, 0, "" };
