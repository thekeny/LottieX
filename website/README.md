# LottieX website

The LottieX landing page uses React, TypeScript, Tailwind CSS and Vite. Use the language dropdown in the navigation bar to switch between Russian and English. The site saves your choice in the browser.

## Serve the website with LottieX

From the repository root, install the website dependencies, then build and start the site.

```sh
npm --prefix website ci
make serve-website
```

Open http://127.0.0.1:8080. `make serve-website` builds the website and the release executable, then uses `website/lottiex.json` to serve the files in `website/dist/` through `lttx`. Node.js is needed for the build. Once built, serve the same files directly with `./build/lttx run --config website/lottiex.json`.

The GitHub Actions workflow installs `lttx` from the latest GitHub release and checks the built website over HTTP before publishing the static files to GitHub Pages.

## Run the website in Docker

From the repository root, build the website image and start it on http://127.0.0.1:8080.

```sh
docker build --target website -t lottiex-website .
docker run --rm -p 127.0.0.1:8080:8080 lottiex-website
```

The Dockerfile starts `lttx run --config /srv/lottiex/lottiex.json`. Inside the container, `lttx` listens on `0.0.0.0:8080` and serves the bundled site.

To publish the image, run **Publish LottieX website image** from `master` in GitHub Actions. It tests the container and pushes `ghcr.io/thekeny/lottiex-website:latest`. To allow pulls without signing in, set the package visibility to public after the first publication. [GitHub Container registry documentation](https://docs.github.com/en/packages/working-with-a-github-packages-registry/working-with-the-container-registry)

```sh
docker run --rm -p 127.0.0.1:8080:8080 ghcr.io/thekeny/lottiex-website:latest
```

## Development commands

Run these commands from `website/`.

```sh
npm ci
npm run dev
npm run build
npm run preview
npm run lint
```

`npm run build` checks types with `tsc -b` and then builds the site into `dist/`.

## Structure

- `src/components/` contains the landing page sections and shared UI components.
- `src/config/` contains types, links, images and translated copy.
- `src/hooks/` contains the GitHub star counter, entrance animation and scroll effects.
- `src/lib/` contains utilities for CSS classes and clipboard access.
- `public/` contains the original `logo.png` and `icon.png`, along with the site's other media.

The GitHub button fetches the current star count from `api.github.com/repos/thekeny/LottieX` and displays it next to its label. The site caches the count in `localStorage` for 10 minutes so it can display a saved count if the API is unavailable or rate-limited.
