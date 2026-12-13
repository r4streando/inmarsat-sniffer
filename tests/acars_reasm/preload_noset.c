/* Negative control for run.sh -p: an la_config_set_int() that changes
 * nothing but reports success, as libacars does for any name. The production
 * binary must then NOT claim SATCOM timers. Test infrastructure only. */
#include <stdbool.h>
bool la_config_set_int(char const *name, long int value) {
    (void)name; (void)value;
    return true;
}
