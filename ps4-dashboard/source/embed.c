/* Linked in at build time: config.ini (config.c reads config_ini ..
 * config_ini_end) and dashboard.yaml, used when Home Assistant has no
 * dashboard file. The Makefile passes their paths as CONFIG_INI and
 * DASHBOARD_YAML. */
#define STR2(x) #x
#define STR(x) STR2(x)

#ifdef __APPLE__
#define SECTION ".section __TEXT,__const\n"
#define SYM(name) ".globl _" name "\n_" name ":\n"
#define END ""
#else
#define SECTION ".section .rodata\n"
#define SYM(name) ".globl " name "\n" name ":\n"
#define END ".previous\n"
#endif

__asm__(SECTION
	SYM("config_ini")
	".incbin \"" STR(CONFIG_INI) "\"\n"
	SYM("config_ini_end")
	".byte 0\n"
	SYM("dashboard_yaml")
	".incbin \"" STR(DASHBOARD_YAML) "\"\n"
	SYM("dashboard_yaml_end")
	".byte 0\n"
	END);
