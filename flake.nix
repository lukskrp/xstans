{
  description = "xstans — modular Linux display server (hard fork of XLibre)";

  inputs = {
    nixpkgs.url = "github:NixOS/nixpkgs/nixos-unstable";
  };

  outputs = { self, nixpkgs }:
    let
      systems = [ "x86_64-linux" "aarch64-linux" ];
      forAllSystems = f: nixpkgs.lib.genAttrs systems (system: f nixpkgs.legacyPackages.${system});
    in {
      packages = forAllSystems (pkgs: rec {
        xstans = pkgs.stdenv.mkDerivation {
          pname = "xstans";
          version = "0.10.0-dev";

          src = self;

          outputs = [ "out" "dev" ];

          strictDeps = true;

          nativeBuildInputs = with pkgs; [
            meson
            ninja
            pkg-config
            gawk
            python3
            rustc
            cargo
          ];

          buildInputs = with pkgs; [
            dbus
            font-util
            libbsd
            libdisplay-info
            libdrm
            libepoxy
            libgbm
            libGL
            libGLU
            libinput
            libpciaccess
            libtirpc
            libunwind
            libx11
            libxau
            libxcb
            libxcb-image
            libxcb-keysyms
            libxcb-render-util
            libxcb-util
            libxcb-wm
            libxcvt
            libxext
            libxfixes
            libxfont_2
            libxkbfile
            libxshmfence
            mesa-gl-headers
            openssl
            pipewire
            pixman
            python3
            systemdLibs
            udev
            xorgproto
            xtrans
            zlib
          ];

          mesonFlags = [
            "-Dxorg=true"
            "-Dxvfb=true"
            "-Dglamor=true"
            "-Dgbm=true"
            "-Ddrm=true"
            "-Ddri3=true"
            "-Dnamespace=true"
            "-Dcap_rust=true"
            "-Dxorg_compat_symlink=false"
            "-Dsystemd_logind=true"
            "-Dseatd_libseat=false"
            "-Dlog_dir=/var/log"
            "-Ddefault_font_path="
            "-Dxkb_bin_dir=${pkgs.xkbcomp}/bin"
            "-Dxkb_dir=${pkgs.xkeyboard-config}/share/X11/xkb"
            "-Dxkb_output_dir=${placeholder "out"}/share/X11/xkb/compiled"
            "-Ddocs=false"
            "-Ddevel-docs=false"
            "-Dtests=false"
          ];

          meta = {
            description = "xstans modular Linux display server (DRM/KMS + GBM/EGL + XSTANS-DISPLAY + XSTANS-CAP)";
            homepage = "https://github.com/lukskrp/xstans";
            license = pkgs.lib.licenses.mit;
            platforms = pkgs.lib.platforms.linux;
            mainProgram = "xstans";
            pkgConfigModules = [ "xstans" ];
          };
        };

        default = xstans;
      });

      devShells = forAllSystems (pkgs: {
        default = pkgs.mkShell {
          name = "xstans-dev";

          nativeBuildInputs = with pkgs; [
            meson
            ninja
            pkg-config
            gawk
            python3
            rustc
            cargo
            xkbcomp
          ];

          buildInputs = with pkgs; [
            dbus
            font-util
            libbsd
            libdisplay-info
            libdrm
            libepoxy
            libgbm
            libGL
            libinput
            libGLU
            libmd
            libpciaccess
            libtirpc
            libunwind
            libx11
            libxau
            libxcb
            libxcb-image
            libxcb-keysyms
            libxcb-render-util
            libxcb-util
            libxcb-wm
            libxcvt
            libxext
            libxfixes
            libxfont_2
            libxkbfile
            libxshmfence
            mesa-gl-headers
            openssl
            pipewire
            pixman
            systemdLibs
            udev
            xkeyboard-config
            xorgproto
            xtrans
            zlib
          ];

          XSTANS_XKB_BIN = "${pkgs.xkbcomp}/bin";
          XSTANS_XKB_DIR = "${pkgs.xkeyboard-config}/share/X11/xkb";

          shellHook = ''
            echo "xstans devShell ready (c_std=gnu17, Linux-only)"
            echo "Configure: meson setup build -Dxkb_bin_dir=\"$XSTANS_XKB_BIN\" -Dxkb_dir=\"$XSTANS_XKB_DIR\" -Ddocs=false"
          '';
        };
      });
    };
}
