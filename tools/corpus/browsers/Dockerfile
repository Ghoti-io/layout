# The browsers layout's corpus is recorded in: stock Chromium (Chrome for Testing) and stock Firefox, each driven over WebDriver
# BiDi by geometry_driver.mjs, which is mounted at run time and is no part of the image. Ghoti.io Layout Paint records its pixel
# corpus in the same image, with its own driver. PINS (one directory up) names the image that was built from this file.
#
# Build, from the library's root:
#   docker build -t localhost/ghoti-layout-oracle-browsers:159.0.8154.112-162.0.2 tools/corpus/browsers
#
# What is pinned, and what is only recorded:
#
#   pinned     the base image, by digest;
#   pinned     Chrome for Testing 159.0.8154.112 (revision 1739869, the Stable of 2026-12-21) and the chromedriver of the same
#              build, by the SHA-256 of their zips. The bucket publishes an MD5 of each, and both hashes below were taken from
#              a download that matched it (chrome-linux64.zip cEjC+KaOO/XJMmRaxC5TDg==, chromedriver-linux64.zip
#              0CX9i5qJ90To6DNLxd8mAA==, base64 as the bucket's x-goog-hash header gives them);
#   pinned     stock Firefox 162.0.2 from Mozilla's release archive, by the SHA-256 Mozilla publishes in the release's SHA256SUMS
#              (linux-x86_64/en-US/firefox-162.0.2.tar.xz);
#   pinned     geckodriver 0.37.1, by the SHA-256 GitHub records for the release asset geckodriver-v0.37.1-linux64.tar.gz;
#   pinned     the WebSocket client (`ws` 8.22.0), by the integrity hash in package-lock.json (installed with `npm ci`);
#   recorded   the Debian nodejs package and the libraries the browsers link, installed from the repositories of the day and
#              written to /opt/browsers/PACKAGES. A rebuild can take others, so PINS names the image by its ID and not by this
#              file: a rebuilt image is another image, and is pinned (and the corpus recorded again) as one.
#
# Everything is fetched here, once, and the container runs with --network none.

FROM docker.io/library/debian@sha256:7792b1f7702a86946cd518db72b6a407302c3e9bc1635634368b878189e8221c

ARG CHROME_VERSION=159.0.8154.112
ARG CHROME_SHA256=6b10f4a9d82f26bff4c2ad4884f3ff955245de7cd8c9ec0745eee485fdd2f4eb
ARG CHROMEDRIVER_SHA256=98c73c3882ea75f7783d6e746ce5e9d03e81132a28c40394e68a52859acd9fa2
ARG FIREFOX_VERSION=162.0.2
ARG FIREFOX_SHA256=3d49013a713e8b3d17782bfc691fc1990f8a29b95c6548b6916b9c7a15106a31
ARG GECKODRIVER_VERSION=0.37.1
ARG GECKODRIVER_SHA256=e815130ea95983e162ae91843b48d3a3ce991735635fce83a647afde21e09f7e

RUN apt-get update \
 && apt-get install -y --no-install-recommends \
      ca-certificates curl unzip xz-utils nodejs npm fonts-liberation libasound2 libatk-bridge2.0-0 \
      libatk1.0-0 libatspi2.0-0 libcairo2 libcups2 libdbus-1-3 libdbus-glib-1-2 libdrm2 libexpat1 \
      libfontconfig1 libgbm1 libglib2.0-0 libgtk-3-0 libnspr4 libnss3 libpango-1.0-0 libu2f-udev \
      libvulkan1 libx11-6 libx11-xcb1 libxcb1 libxcomposite1 libxdamage1 libxext6 libxfixes3 \
      libxkbcommon0 libxrandr2 libxt6 \
 && rm -rf /var/lib/apt/lists/*

RUN set -eu; cd /tmp \
 && curl -fsSL --retry 3 "https://storage.googleapis.com/chrome-for-testing-public/${CHROME_VERSION}/linux64/chrome-linux64.zip" -o chrome.zip \
 && echo "${CHROME_SHA256}  chrome.zip" | sha256sum -c - \
 && curl -fsSL --retry 3 "https://storage.googleapis.com/chrome-for-testing-public/${CHROME_VERSION}/linux64/chromedriver-linux64.zip" -o chromedriver.zip \
 && echo "${CHROMEDRIVER_SHA256}  chromedriver.zip" | sha256sum -c - \
 && curl -fsSL --retry 3 "https://archive.mozilla.org/pub/firefox/releases/${FIREFOX_VERSION}/linux-x86_64/en-US/firefox-${FIREFOX_VERSION}.tar.xz" -o firefox.tar.xz \
 && echo "${FIREFOX_SHA256}  firefox.tar.xz" | sha256sum -c - \
 && curl -fsSL --retry 3 "https://github.com/mozilla/geckodriver/releases/download/v${GECKODRIVER_VERSION}/geckodriver-v${GECKODRIVER_VERSION}-linux64.tar.gz" -o geckodriver.tar.gz \
 && echo "${GECKODRIVER_SHA256}  geckodriver.tar.gz" | sha256sum -c - \
 && unzip -q chrome.zip -d /opt && mv /opt/chrome-linux64 /opt/chrome \
 && unzip -q chromedriver.zip -d /opt && mv /opt/chromedriver-linux64 /opt/chromedriver \
 && tar -xJf firefox.tar.xz -C /opt \
 && mkdir /opt/geckodriver && tar -xzf geckodriver.tar.gz -C /opt/geckodriver \
 && rm -f chrome.zip chromedriver.zip firefox.tar.xz geckodriver.tar.gz \
 && /opt/chrome/chrome --version | grep -q "^Google Chrome for Testing ${CHROME_VERSION}" \
 && /opt/chromedriver/chromedriver --version | grep -q "^ChromeDriver ${CHROME_VERSION} " \
 && /opt/firefox/firefox --version | grep -q "^Mozilla Firefox ${FIREFOX_VERSION}$" \
 && /opt/geckodriver/geckodriver --version | grep -q "^geckodriver ${GECKODRIVER_VERSION} "

WORKDIR /opt/browsers
COPY package.json package-lock.json /opt/browsers/

RUN npm ci --ignore-scripts --no-audit --no-fund \
 && dpkg-query -W -f='${Package} ${Version}\n' > /opt/browsers/PACKAGES \
 && echo "chrome=${CHROME_SHA256} chromedriver=${CHROMEDRIVER_SHA256} firefox=${FIREFOX_SHA256} geckodriver=${GECKODRIVER_SHA256}" > /opt/browsers/ARCHIVES

ENV HOME=/tmp MOZ_HEADLESS=1
