{
  description = "GCC/Clang environment for C/C++ development";

  inputs.nixpkgs.url = "github:NixOS/nixpkgs/nixos-unstable";

  outputs = { nixpkgs, ... }:
    let
      system = "x86_64-linux";
      pkgs = import nixpkgs { inherit system; };

      llvm = pkgs.llvmPackages;

      # Cross set: host = x86_64-linux-musl, fully static
      staticPkgs = pkgs.pkgsStatic;
      staticLLVM = staticPkgs.llvmPackages;

      dependencyLibs = with pkgs; [
        nghttp2
      ];

      depPackages = with pkgs; [
      ];

      commonPackages = with pkgs; [
        ps_mem
        ncdu
      ] ++ depPackages;

      buildTools = with pkgs; [
        cmake
        ninja
        pkg-config
        sccache
      ] ++ dependencyLibs;

      llvmTools = with pkgs; [
        llvmPackages.lldb
        llvmPackages.clang-tools
        llvmPackages.lld
      ];

      # Same tools, taken from the static set so splicing picks
      # the build-platform variants with the right target prefix.
      staticBuildTools = with staticPkgs; [
        cmake
        ninja
        pkg-config
      ] ++ [ pkgs.sccache ];

      # Native-running LLVM tools only (no compiler here!): lld is fine
      # for linking musl targets, clangd/clang-tidy are just for editing.
      staticLlvmTools = with pkgs.llvmPackages; [
        lldb
        lld
        clang-tools
      ];
    in
    {
      devShells.${system} = {

        clang = pkgs.mkShell.override { stdenv = llvm.libcxxStdenv; } {
          packages = commonPackages;
          nativeBuildInputs = llvmTools ++ buildTools;
        };

        gcc = pkgs.mkShell.override { stdenv = pkgs.gccStdenv; } {
          packages = commonPackages;
          nativeBuildInputs = buildTools;
        };

        portable-dist = staticPkgs.mkShell.override {
          stdenv = staticLLVM.libcxxStdenv;
        } {
          packages = commonPackages;
        
          nativeBuildInputs = staticLlvmTools ++ staticBuildTools ++ [
            pkgs.llvmPackages.llvm   # llvm-readelf, llvm-objdump, llvm-nm, ...
          ];
        
          buildInputs = [
            staticPkgs.jemalloc
            staticLLVM.libunwind
          ];
        
          shellHook = ''
            export CFLAGS="-O2"
            export CXXFLAGS="-O2 -std=c++20"
        
            # Use LLVM's unwinder/runtime instead of libgcc_eh
            export NIX_CFLAGS_LINK="$NIX_CFLAGS_LINK -rtlib=compiler-rt -unwindlib=libunwind"
        
            echo "CXX:    $CXX"
            echo "Target: $($CXX -dumpmachine)"
          '';
        };
      };
    };
}
