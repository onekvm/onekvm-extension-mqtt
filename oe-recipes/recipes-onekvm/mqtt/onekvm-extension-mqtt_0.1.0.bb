SUMMARY = "OneKVM MQTT and Home Assistant integration"
HOMEPAGE = "https://github.com/onekvm/onekvm-extension-mqtt"
LICENSE = "GPL-3.0-only & BSD-3-Clause & MIT"
LIC_FILES_CHKSUM = "file://LICENSE;md5=1ebbd3e34237af26da5dc08a4e440464"
ONEKVM_COMPONENT_GIT_URI ??= "git://github.com/onekvm/onekvm-extension-mqtt.git;protocol=https;branch=main"
ONEKVM_COMPONENT_SRCREV ??= ""
SRC_URI = "${ONEKVM_COMPONENT_GIT_URI}"
SRCREV = "${ONEKVM_COMPONENT_SRCREV}"
inherit cmake pkgconfig onekvm-extension
DEPENDS = "json-c mosquitto cjson patchelf-native"
RDEPENDS:${PN} += "onekvm-extension-storage-transaction-write onekvm-extension-dedicated-account"
ONEKVM_EXTENSION_ID = "mqtt"
ONEKVM_EXTENSION_API_VERSION = "2"
ONEKVM_EXTENSION_MANIFEST_TEMPLATE = "${S}/manifest.json.in"
EXTRA_OECMAKE += " \
    -DCMAKE_INSTALL_PREFIX=${ONEKVM_EXTENSION_ROOT} \
    -DONEKVM_EXTENSION_VERSION=${PV} \
    -DONEKVM_EXTENSION_ARCH=${TARGET_ARCH} \
"

# These copies keep debug info until this recipe splits it into the -dbg IPK.
# Keep them out of the global shlib provider list and system ldconfig paths.
PRIVATE_LIBS:${PN} = "libmosquitto.so.1 libcjson.so.1"
FILES:${PN}-dbg += "${ONEKVM_EXTENSION_ROOT}/runtime/.debug"

do_install:append() {
    private="${RECIPE_SYSROOT}/sysroot-only/onekvm-mqtt"
    runtime="${D}${ONEKVM_EXTENSION_ROOT}/runtime"
    install -d "$runtime"
    install -m 0755 "$private/libmosquitto.so.1" "$private/libcjson.so.1" "$runtime/"
    ${STAGING_BINDIR_NATIVE}/patchelf --set-rpath '$ORIGIN' "$runtime/libmosquitto.so.1"
    install -m 0644 "$private/Mosquitto-LICENSE" "$private/Mosquitto-NOTICE.md" \
        "$private/cJSON-LICENSE" "$runtime/"
}
