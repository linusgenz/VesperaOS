#!/bin/bash

VERSION_MAJOR=1
VERSION_MINOR=0
VERSION_PATCH=0
VERSION_STAGE="dev"
VERSION_NAME="lunar eclipse"
VERSION_BUILD=$(date +%Y%m%d)-g$(git rev-parse --short HEAD)

cat <<EOF > "$(dirname "$0")/../kernel/kversion.h"
#ifndef VESPERAOS_KVERSION_H
#define VESPERAOS_KVERSION_H

#define VERSION_MAJOR ${VERSION_MAJOR}U
#define VERSION_MINOR ${VERSION_MINOR}U
#define VERSION_PATCH ${VERSION_PATCH}U
#define VERSION_STAGE "${VERSION_STAGE}"
#define VERSION_BUILD "${VERSION_BUILD}"
#define VERSION_NAME "${VERSION_NAME}"
#define VERSION_RELEASE "${VERSION_MAJOR}.${VERSION_MINOR}.${VERSION_PATCH}-${VERSION_STAGE}"

#define VERSION_STRING "Vespera '" VERSION_NAME "' (" VERSION_STAGE ") x86_64 " \\
                       VERSION_RELEASE "+" VERSION_BUILD

inline const char* get_kernel_version() {
    return VERSION_STRING;
}

#endif // VESPERAOS_KVERSION_H
EOF
