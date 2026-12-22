{
  description = "GridLock: Open-source graphical debugger for parallel and HPC applications";

  inputs = {
    nixpkgs.url = "github:NixOS/nixpkgs/nixos-unstable";
    qt-advanced-stylesheets = {
      url = "github:githubuser0xFFFF/Qt-Advanced-Stylesheets/892fddd857e2aa2b42288b60a31d567861de1e34";
      flake = false;
    };
  };

  outputs = { self, nixpkgs, qt-advanced-stylesheets }:
    let
      supportedSystems = [ "x86_64-linux" "aarch64-linux" ];
      forAllSystems = nixpkgs.lib.genAttrs supportedSystems;
    in
    {
      packages = forAllSystems (system:
        let
          pkgs = nixpkgs.legacyPackages.${system};
          inherit (pkgs) lib;

          mkGridlock = { lite ? false }:
            let
              qtAdvancedStylesheets = pkgs.stdenv.mkDerivation {
                pname = "qt-advanced-stylesheets";
                version = "1.0.5";
                src = qt-advanced-stylesheets;

                nativeBuildInputs = [
                  pkgs.cmake
                  pkgs.ninja
                  pkgs.qt6.wrapQtAppsHook
                ];

                buildInputs = [
                  pkgs.qt6.qtbase
                  pkgs.qt6.qtdeclarative
                  pkgs.qt6.qtsvg
                ];

                dontWrapQtApps = true;

                cmakeFlags = [
                  "-DQT_VERSION_MAJOR=6"
                  "-DACSS_BUILD_EXAMPLES=OFF"
                  "-DCMAKE_BUILD_TYPE=Release"
                ];
              };
            in
            pkgs.stdenv.mkDerivation {
              pname = if lite then "gridlock-lite" else "gridlock";
              version = "0.18.1";
              src = self;

              nativeBuildInputs = [
                pkgs.meson
                pkgs.ninja
                pkgs.cmake
                pkgs.pkg-config
                pkgs.qt6.wrapQtAppsHook
              ];

              buildInputs = [
                pkgs.qt6.qtbase
                pkgs.qt6.qtdeclarative
                pkgs.qt6.qtsvg
                pkgs.qt6.qtwayland
                pkgs.tomlplusplus
                qtAdvancedStylesheets
              ] ++ lib.optionals (!lite) [
                pkgs.qt6.qttools
                pkgs.lxqt.qtermwidget
                pkgs.sqlite
                pkgs.luajit
                pkgs.elfutils
                pkgs.hwloc
                pkgs.capstone
                pkgs.tree-sitter
                pkgs.openmpi
                pkgs.gfortran
                pkgs.gdb
                pkgs.binutils
              ];

              dontUseCmakeConfigure = true;

              postPatch = ''
                rm -rf external/Qt-Advanced-Stylesheets
                cp -r ${qt-advanced-stylesheets} external/Qt-Advanced-Stylesheets
                chmod -R u+w external/Qt-Advanced-Stylesheets
              '';

              preConfigure = ''
                export CMAKE_PREFIX_PATH="${qtAdvancedStylesheets}''${CMAKE_PREFIX_PATH:+:$CMAKE_PREFIX_PATH}"
                export PKG_CONFIG_PATH="${qtAdvancedStylesheets}/lib/pkgconfig''${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}"
              '';

              mesonBuildType = "release";

              mesonFlags = lib.optionals lite [
                "-Dsql=disabled"
                "-Dsvg=disabled"
                "-Dqtermwidget=disabled"
                "-Dlua=disabled"
                "-Dplugin_playground=false"
              ];

              qtWrapperArgs = lib.optionals (!lite) [
                "--suffix" "PATH" ":" (lib.makeBinPath [
                  pkgs.gdb
                  pkgs.openmpi
                  pkgs.binutils
                ])
              ];

              meta = {
                description = "Graphical MPI, OpenMP, and native binary debugger for HPC workflows";
                homepage = "https://github.com/bnorthern42/GridLock";
                license = lib.licenses.mit;
                platforms = [ "x86_64-linux" "aarch64-linux" ];
                mainProgram = "gridlock";
              };
            };

          fullPkg = mkGridlock { lite = false; };
          litePkg = mkGridlock { lite = true; };
        in
        {
          default = fullPkg;
          full = fullPkg;
          lite = litePkg;
        });

      apps = forAllSystems (system: {
        default = {
          type = "app";
          program = "${self.packages.${system}.default}/bin/gridlock";
        };
        lite = {
          type = "app";
          program = "${self.packages.${system}.lite}/bin/gridlock";
        };
      });

      devShells = forAllSystems (system:
        let
          pkgs = nixpkgs.legacyPackages.${system};
        in
        {
          default = pkgs.mkShell {
            inputsFrom = [ self.packages.${system}.full ];

            packages = with pkgs; [
              clang-tools
              lldb
              elfutils
              patchelf
              man-db
            ];

            shellHook = ''
              export QT_QPA_PLATFORM="''${QT_QPA_PLATFORM:-wayland;xcb}"
            '';
          };
        });
    };
}
