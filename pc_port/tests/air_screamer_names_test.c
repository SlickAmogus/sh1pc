/* air_screamer_names_test.c — air_screamer.h declares the Air Screamer's parts
 * under the names the symbol tables give them
 * (configs/USA/maps/sym.map0_s01.txt), which is what a caller of the header
 * writes. A name missing from the header does not compile here. */
#include <stdio.h>

#include "bodyprog/bodyprog.h"
#include "maps/shared.h"
#include "maps/characters/air_screamer.h"

#define DECLARES_PART(fn) \
    _Static_assert(_Generic(&(fn), void (*)(s_SubCharacter*): 1, default: 0), #fn " is not void (s_SubCharacter*)")

DECLARES_PART(AirScreamer_GroundWarp);
DECLARES_PART(AirScreamer_Control_0);

int main(void)
{
    printf("air_screamer_names_test: OK\n");
    return 0;
}
