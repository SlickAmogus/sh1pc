/* larval_stalker_names_test.c — larval_stalker.h declares the Larval Stalker's
 * parts under the names the symbol tables give them
 * (configs/USA/maps/sym.map1_s00.txt), which is what a caller of the header
 * writes. A name missing from the header does not compile here. */
#include <stdio.h>

#include "bodyprog/bodyprog.h"
#include "maps/shared.h"
#include "maps/characters/larval_stalker.h"

#define DECLARES_PART(fn) \
    _Static_assert(_Generic(&(fn), void (*)(s_SubCharacter*): 1, default: 0), #fn " is not void (s_SubCharacter*)")

DECLARES_PART(LarvalStalker_ControlUpdate);
DECLARES_PART(LarvalStalker_Init);
DECLARES_PART(LarvalStalker_CollisionUpdate);

int main(void)
{
    printf("larval_stalker_names_test: OK\n");
    return 0;
}
