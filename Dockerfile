FROM debian:bookworm-slim AS build

RUN apt-get update && apt-get install -y --no-install-recommends g++ make && rm -rf /var/lib/apt/lists/*
WORKDIR /src
COPY Makefile ./
COPY includes/ includes/
COPY src/ src/
RUN make release

FROM node:24-bookworm-slim AS website-build

WORKDIR /src/website
COPY website/package.json website/package-lock.json ./
RUN npm ci
COPY website/index.html website/vite.config.ts website/tsconfig*.json ./
COPY website/public/ public/
COPY website/src/ src/
COPY scripts/install.sh /src/scripts/install.sh
RUN npm run build && install -m 644 /src/scripts/install.sh dist/install.sh

FROM debian:bookworm-slim AS runtime

RUN apt-get update && apt-get install -y --no-install-recommends libstdc++6 && rm -rf /var/lib/apt/lists/*
COPY --from=build /src/build/lttx /usr/local/bin/lttx
USER 65532:65532
WORKDIR /etc/lottiex
EXPOSE 8080
ENTRYPOINT ["lttx"]
CMD ["run"]

FROM runtime AS website

WORKDIR /srv/lottiex
COPY --from=website-build /src/website/dist/ dist/
COPY website/lottiex.container.json lottiex.json
ENTRYPOINT ["lttx", "run"]
CMD ["--config", "/srv/lottiex/lottiex.json"]

FROM runtime AS server
