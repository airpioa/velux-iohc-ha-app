ARG BUILD_FROM
FROM $BUILD_FROM

RUN apt-get update && \
    apt-get install -y --no-install-recommends python3 python3-pip jq libusb-1.0-0 && \
    pip3 install --no-cache-dir --break-system-packages paho-mqtt pyocd && \
    rm -rf /var/lib/apt/lists/*

COPY rootfs /
COPY run.sh /
COPY velux_mqtt_bridge.py /
COPY firmware/velux.hex /firmware/velux.hex

RUN chmod a+x /run.sh /velux_mqtt_bridge.py /etc/s6-overlay/s6-rc.d/velux/run
