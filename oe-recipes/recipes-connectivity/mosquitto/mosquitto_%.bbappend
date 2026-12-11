# Stage a private copy from the install tree after the normal sysroot strip.
SYSROOT_PREPROCESS_FUNCS:append:class-target = " onekvm_mqtt_stage_mosquitto"

onekvm_mqtt_stage_mosquitto() {
    private="${SYSROOT_DESTDIR}/sysroot-only/onekvm-mqtt"
    install -Dm0755 "${D}${libdir}/libmosquitto.so.1" "$private/libmosquitto.so.1"
    install -m 0644 "${S}/edl-v10" "$private/Mosquitto-LICENSE"
    install -m 0644 "${S}/NOTICE.md" "$private/Mosquitto-NOTICE.md"
}
