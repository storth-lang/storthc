{
  description = "Storth C compiler";

  inputs.nixpkgs.url = "github:NixOS/nixpkgs/nixos-unstable";

  outputs = { self, nixpkgs }:
    let
      system = "x86_64-linux";
      pkgs = import nixpkgs { inherit system; };

      storth = pkgs.stdenv.mkDerivation {
        pname = "storth";
        version = "0.2.2";

        src = ./.;

        nativeBuildInputs = with pkgs; [
          gcc15
          binutils
          gnumake
          git
          gnutar
          gzip
          perl
          coreutils
        ];

        dontConfigure = true;

        buildPhase = ''
          runHook preBuild

          export CC="${pkgs.gcc15}/bin/gcc"

          cc nob.c -o nob
          ./nob

          runHook postBuild
        '';

        installPhase = ''
          runHook preInstall

          export STORTH_PREFIX="$out"
          ./nob install

          runHook postInstall
        '';
      };
    in {
      packages.${system}.default = storth;
    };
}
