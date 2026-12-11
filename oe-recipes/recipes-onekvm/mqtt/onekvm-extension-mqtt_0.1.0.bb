SUMMARY = "OneKVM MQTT and Home Assistant integration"
HOMEPAGE = "https://github.com/onekvm/onekvm-extension-mqtt"
LICENSE = "GPL-3.0-only"
LIC_FILES_CHKSUM = "file://LICENSE;md5=1ebbd3e34237af26da5dc08a4e440464"
ONEKVM_COMPONENT_GIT_URI ??= "git://github.com/onekvm/onekvm-extension-mqtt.git;protocol=https;branch=main"
ONEKVM_COMPONENT_SRCREV ??= ""
SRC_URI = "${ONEKVM_COMPONENT_GIT_URI}"
SRCREV = "${ONEKVM_COMPONENT_SRCREV}"
inherit cmake pkgconfig onekvm-extension
DEPENDS = "json-c mosquitto"
RDEPENDS:${PN} += "onekvm-extension-storage-transaction-write onekvm-extension-dedicated-account"
ONEKVM_EXTENSION_ID = "mqtt"
ONEKVM_EXTENSION_API_VERSION = "2"
ONEKVM_EXTENSION_MANIFEST_TEMPLATE = "${S}/manifest.json.in"
EXTRA_OECMAKE += " \
    -DCMAKE_INSTALL_PREFIX=${ONEKVM_EXTENSION_ROOT} \
    -DONEKVM_EXTENSION_VERSION=${PV} \
    -DONEKVM_EXTENSION_ARCH=${TARGET_ARCH} \
"

# Copy the SONAME entry from the same sysroot used for the link. Keep the
# private copy out of OE global shlib provider registration. The runtime
# directory also avoids the ldconfig postinst OE adds for lib directories.
PRIVATE_LIBS:${PN} = "libmosquitto.so.1"
FILES:${PN}-dbg += "${ONEKVM_EXTENSION_ROOT}/runtime/.debug"

do_install:append() {
    install -d ${D}${ONEKVM_EXTENSION_ROOT}/runtime
    install -m 0755 ${RECIPE_SYSROOT}${libdir}/libmosquitto.so.1 \
        ${D}${ONEKVM_EXTENSION_ROOT}/runtime/libmosquitto.so.1
}
