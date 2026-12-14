FROM python:3.12-slim-bookworm
ENV DEBIAN_FRONTEND=noninteractive PIP_DISABLE_PIP_VERSION_CHECK=1
RUN apt-get update && apt-get install -y --no-install-recommends nodejs npm libsdl2-2.0-0 libglib2.0-0 libpixman-1-0 zlib1g libsndio7.0 libpng16-16 build-essential cmake ninja-build git xvfb xauth && rm -rf /var/lib/apt/lists/*
RUN pip install --no-cache-dir pebble-tool==5.3.3 pillow uv
RUN yes | pebble sdk install 4.44 && pebble --version
WORKDIR /work/harmony-pebble
