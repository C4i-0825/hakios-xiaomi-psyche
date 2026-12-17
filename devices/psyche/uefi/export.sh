#!/bin/bash
# Save the psyche platform from Mu-Silicium/ into files/ here (uefi/export.sh runs this; HakiOS's own changes are uefi/'s).
set -e
cd "$(dirname "$(readlink -f "$0")")"
MU=${MU:-../../../Mu-Silicium}
mkdir -p files/Resources/Configs files/Resources/DTBs files/Platforms/Xiaomi files/Binaries
rm -rf files/Platforms/Xiaomi/psychePkg
cp -r $MU/Platforms/Xiaomi/psychePkg files/Platforms/Xiaomi/
cp $MU/Resources/Configs/psyche.toml files/Resources/Configs/
[ -f $MU/Resources/DTBs/psyche.dtb ] && cp $MU/Resources/DTBs/psyche.dtb files/Resources/DTBs/
[ -d $MU/Binaries/psyche ] && cp -r $MU/Binaries/psyche files/Binaries/
find files -name __pycache__ -prune -exec rm -rf {} +
echo "devices/psyche/uefi/export.sh: $(find files -type f | wc -l) files"
