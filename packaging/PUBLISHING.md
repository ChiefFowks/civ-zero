# Publishing Civ Zero

Two places: **GitHub** (the source, public) and the **CardputerZero store** (the .deb package, through M5Stack's `czdev` tool).
Do GitHub first: the store process wants a public repository.

## 0. Fill in your details (once)
- `LICENSE`: replace `YOUR NAME HERE`.
- `packaging/app-builder.json`: under `store`, replace `source_repo` (your GitHub repo URL) and `author.github` / `author.display_name`.
- NEVER upload your private secrets folder (`PRIVATE-secrets.zip`). `.gitignore` already blocks the usual file names, but check `git status` before every commit.

## 1. GitHub
1. Create a free account at github.com, then click **New repository**. Name it `civ-zero`, set it **Public**, and do NOT tick "add a README".
2. On your PC (install "Git for Windows" first), unzip the project, open PowerShell in the project folder and run:
   ```
   git init
   git add .
   git status
   git commit -m "Civ Zero 1.0.0"
   git branch -M main
   git remote add origin https://github.com/YOUR-NAME/civ-zero.git
   git push -u origin main
   ```
   Look at the `git status` list before committing: it must show no `.key`, `.secret`, `codes.txt` or `private` files.
   GitHub opens a browser window to sign you in the first time you push.

## 2. Build the store package (on the CardputerZero)
```
sudo apt install git git-lfs
MAINTAINER="Your Name <you@example.com>" sh packaging/build-deb.sh
```
This writes `build/civ-zero_1.0.0_<arch>.deb`. Use a real email address: the store's checks include an email check.

## 3. Upload to the store (czdev)
M5Stack's tool is in the CardputerZero AppBuilder repository (github.com/m5stack/CardputerZero-AppBuilder). Needs python3, git, git-lfs and dpkg-deb.
```
git clone https://github.com/m5stack/CardputerZero-AppBuilder
cd CardputerZero-AppBuilder
./czdev login                                   # GitHub device sign-in
./czdev bump --deb ~/cardputer-civ/build/civ-zero_1.0.0_*.deb     # shows the next valid version
./czdev publish --deb ~/cardputer-civ/build/civ-zero_1.0.0_*.deb  # preflight checks, then opens a pull request
```
`publish` prints a pull-request link. An M5Stack admin reviews and merges it, then the app appears in the Store.
Preflight needs a `.desktop` file, a valid version, a size under the limit and at least one 320x170 screenshot in the `store` section: all provided.
If preflight complains about the `runtime` / `lvgl_version` fields in `app-builder.json`, tell me the message: this app is a native program, not an LVGL one, and I could not confirm how the store treats that.

## 4. Releasing an update
1. Raise `version` in `packaging/app-builder.json` (and `--version` text in `app/civ_zero.cpp`).
2. Rebuild the .deb, run `czdev bump` to confirm the number, then `czdev publish` again. Push the code to GitHub too.
Store text or screenshot changes only: `./czdev publish --meta-only`.
