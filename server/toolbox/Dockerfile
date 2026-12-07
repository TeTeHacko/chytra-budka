# Helper image for the budka stack: cert generation (openssl), MQTT test
# clients (mosquitto-clients), htpasswd (apache2-utils). Used by the certs-init
# one-shot service and by scripts/ (init-secrets.sh, dev-pki.sh, verification).
FROM alpine:3.24@sha256:f59abe656b692d901e184be3445e084786602108599d2a51d229c0f5a48c71bf
RUN apk add --no-cache openssl mosquitto-clients apache2-utils
