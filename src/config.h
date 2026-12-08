#ifndef CONFIG_H
#define CONFIG_H

/*
 * Configuration loading and validation.
 *
 * IDR is configured through environment variables (IDR_*). Phase 5
 * adds two more layers on top:
 *
 *   1. a configuration file (KEY=VALUE lines), and
 *   2. command-line flags.
 *
 * Precedence, highest first:
 *
 *   command-line flag > environment variable > configuration file > default
 *
 * This module resolves the layers once at startup and exports the
 * merged result back into the environment, so the rest of the
 * codebase keeps using getenv() unchanged.
 */

#define CONFIG_CONTINUE 1
#define CONFIG_ERROR    0
#define CONFIG_EXIT     2   /* --help or --version printed */

/*
 * Parse command-line arguments and the configuration file, validate
 * every recognized setting, and export the merged values into the
 * environment.
 *
 * Returns CONFIG_CONTINUE to start the server, CONFIG_ERROR when the
 * configuration is invalid, and CONFIG_EXIT when --help or --version
 * was handled and the process should exit successfully.
 */
int config_init(int argc, char **argv);

/*
 * Path of the configuration file that was loaded, or NULL when no
 * file was used.
 */
const char *config_file_path(void);

/*
 * Print the command-line usage and the configuration file reference
 * to stdout.
 */
void config_print_usage(const char *program);

#endif
