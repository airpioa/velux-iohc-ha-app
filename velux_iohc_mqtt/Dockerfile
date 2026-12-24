ARG BUILD_FROM
FROM $BUILD_FROM

RUN apk add --no-cache python3 py3-pip py3-paho-mqtt jq libusb && \
    pip3 install --no-cache-dir --break-system-packages pyocd

COPY run.sh /
COPY velux_mqtt_bridge.py /
COPY firmware/velux.hex /firmware/velux.hex

RUN chmod a+x /run.sh /velux_mqtt_bridge.py

CMD [ "/run.sh" ]
