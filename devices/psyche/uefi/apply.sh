#!/bin/bash
# The psyche platform on HakiOS's UEFI: uefi/apply.sh (Mu-Silicium with HakiOS's changes and banner), with this phone's
# platform from files/ here. Vendor binaries stay out of git (files/Binaries/psyche/README.md).
exec "$(dirname "$(readlink -f "$0")")/../../../uefi/apply.sh" psyche
