SUMMARY = "SNN Kernel Driver for KV260 Spiking Neural Network Accelerator"
DESCRIPTION = "Platform driver for snn_top_hls IP core via AXI4-Lite at 0xA0000000"
LICENSE = "GPL-2.0-only"
LIC_FILES_CHKSUM = "file://${COMMON_LICENSE_DIR}/GPL-2.0-only;md5=801f80980d171dd6425610833a22dbe6"

SRC_URI = " \
    file://snn_driver.c \
    file://snn_driver.h \
    file://snn_test.c \
    file://Makefile \
"

S = "${WORKDIR}"

inherit module

BITSTREAM_FILE = "${DEPLOY_DIR}/images/linux/design_1_wrapper.bit"

do_compile:append() {
    unset CFLAGS CPPFLAGS CXXFLAGS
    ${CC} ${LDFLAGS} -O2 -Wall -o snn_test ${S}/snn_test.c

    if [ -f "${BITSTREAM_FILE}" ]; then
        bootgen -b -w -o ${B}/design_1_wrapper.bit.bin -i bit -o bin ${BITSTREAM_FILE} 2>/dev/null || \
        python3 -c "import sys; data=open(sys.argv[1],'rb').read(); open(sys.argv[2],'wb').write(data[16:])" "${BITSTREAM_FILE}" ${B}/design_1_wrapper.bit.bin
    fi
}

do_install:append() {
    install -d ${D}${bindir}
    install -m 0755 ${B}/snn_test ${D}${bindir}/

    install -d ${D}${sysconfdir}/modules-load.d
    echo "snn_driver" > ${D}${sysconfdir}/modules-load.d/snn-driver.conf

    if [ -f "${B}/design_1_wrapper.bit.bin" ]; then
        install -d ${D}${base_libdir}/firmware
        install -m 0644 ${B}/design_1_wrapper.bit.bin ${D}${base_libdir}/firmware/
    fi
}

FILES:${PN} += " \
    ${bindir}/snn_test \
    ${sysconfdir}/modules-load.d/snn-driver.conf \
    ${base_libdir}/firmware/design_1_wrapper.bit.bin \
"
