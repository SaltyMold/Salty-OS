#include <assert.h>
#include <stdlib.h>

/* liba delegates the definition of __assert to its users. The legacy kernel
 * has no console: an assertion simply aborts (and resets the calculator). */
void __attribute__((noinline)) __assert(const char * expression, const char * file, int line) {
  abort();
}
