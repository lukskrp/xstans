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
