{
  description = "Logos Tower — vertical jumper on gamekit.";

  nixConfig = {
    extra-substituters = [ "https://cache.nix.logos.co/public" ];
    extra-trusted-public-keys = [ "public:l4HrXgL4nw246+LBh2SOJyhz64BoGegOYLheT/iIAPU=" ];
  };

  inputs = {
    logos-module-builder.url = "github:logos-co/logos-module-builder/0.3.1";
    # Same assets/ tree inside each variant as at the package root, so Basecamp's
    # installed-tree hash matches. See core/packaging/nix-bundle-lgx/bundle.sh.
    nix-bundle-lgx.url = "path:./core/packaging/nix-bundle-lgx";
    logos-module-builder.inputs.nix-bundle-lgx.follows = "nix-bundle-lgx";
    logos_tower_core.url = "path:./core";
    logos_tower_core.inputs.logos-module-builder.follows = "logos-module-builder";
    logos_tower_core.inputs.nix-bundle-lgx.follows = "nix-bundle-lgx";
  };

  outputs = inputs@{ logos-module-builder, ... }:
    logos-module-builder.lib.mkLogosQmlModule {
      src = ./.;
      configFile = ./metadata.json;
      flakeInputs = inputs;
    };
}
