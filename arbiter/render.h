#ifndef CR_ARB_RENDER_H
#define CR_ARB_RENDER_H

#include "shared.h"

namespace cr_arb {

void* render_thread(void* arg);  // arg is cr::GameState*

}  // namespace cr_arb

#endif
