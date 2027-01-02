/* cybil_names_test.c — cybil.h declares Cybil's parts as functions under the
 * names the symbol tables give them (configs/USA/maps/sym.map0_s01.txt), which
 * is what a caller of the header writes, and cybil.c calls them before it
 * defines them. A name the header does not declare as a function does not
 * compile here. */
#include <stdio.h>

#include "bodyprog/bodyprog.h"
#include "maps/shared.h"
#include "maps/characters/cybil.h"

#define DECLARES_PART(fn, type) \
    _Static_assert(_Generic(&(fn), type: 1, default: 0), #fn " is not " #type)

DECLARES_PART(Cybil_AnimUpdate,      void (*)(s_SubCharacter*, s_AnmHeader*, GsCOORDINATE2*));
DECLARES_PART(Cybil_MovementUpdate,  void (*)(s_SubCharacter*, GsCOORDINATE2*));
DECLARES_PART(Cybil_AnimStateUpdate, void (*)(s_SubCharacter*, GsCOORDINATE2*));
DECLARES_PART(Cybil_Init,            void (*)(s_SubCharacter*));

int main(void)
{
    printf("cybil_names_test: OK\n");
    return 0;
}
