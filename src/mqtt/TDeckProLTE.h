#pragma once

#ifdef T_DECK_PRO_LTE
#include <Client.h>

namespace TDeckProLTE
{
bool ready();
bool ensureReady();
void invalidate();
Client &client();
}
#endif
