// Force PlatformIO's chain LDF to compile lib/wireguard_lwip. MicroLink
// (lib/microlink) references its wireguardif_* symbols, but a lib->lib
// dependency reached only through -I include paths isn't auto-discovered, so
// wireguard_lwip's .c files weren't built and the link failed. This deck_core
// TU pulls the header, marking wireguard_lwip a dependency of deck_core.
#include "wireguardif.h"
