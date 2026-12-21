ARG ALT=alt@sha256:5edc92edf6bc866824427f05834ffff3f815974fc1cd9840e0dda2492d11ce30
FROM ${ALT} AS catalog
RUN set -ex; \
    rm -f /etc/apt/sources.list.d/*.list; \
    for arch in x86_64 noarch; do \
        echo "rpm [p10] http://mirror.yandex.ru/altlinux p10/branch/$arch classic"; \
    done > /etc/apt/sources.list; \
    echo 'gcc-c++ make qt5-base-devel qt5-svg-devel libzip-devel fontconfig fonts-ttf-liberation qt5-translations xorg-xvfb xdotool' > /packages; \
    apt-get update; \
    apt-get --print-uris -y install $(cat /packages) > /uris; \
    head -80 /uris

# Use HTTPS to retrieve packages listed by ALT's signed repository.
FROM python:3.12-slim AS fetch
COPY --from=catalog /uris /uris
COPY fetch_rpms.py /
RUN python /fetch_rpms.py

FROM catalog
RUN --mount=from=fetch,source=/archives,target=/archives \
    cp /archives/*.rpm /var/cache/apt/archives/ && \
    apt-get --no-download install -y $(cat /packages) && apt-get clean
