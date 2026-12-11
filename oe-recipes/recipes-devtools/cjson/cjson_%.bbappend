SYSROOT_PREPROCESS_FUNCS:append:class-target = " onekvm_mqtt_stage_cjson"

onekvm_mqtt_stage_cjson() {
    private="${SYSROOT_DESTDIR}/sysroot-only/onekvm-mqtt"
    install -Dm0755 "${D}${libdir}/libcjson.so.1" "$private/libcjson.so.1"
    install -m 0644 "${S}/LICENSE" "$private/cJSON-LICENSE"
}
