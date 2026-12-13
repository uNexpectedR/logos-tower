{
  description = "logos_tower_core: Logos Tower on gamekit";

  inputs = {
    # Basecamp 0.3.x: builder 0.3.1 (release tag).
    logos-module-builder.url = "github:logos-co/logos-module-builder/0.3.1";
    # Patched bundler: variant payloads include root assets/ so install hashes match.
    nix-bundle-lgx.url = "path:./packaging/nix-bundle-lgx";
    logos-module-builder.inputs.nix-bundle-lgx.follows = "nix-bundle-lgx";
    # Delivery 0.4 or newer (0.3 has the fleet's old keys). The leaderboard calls it by name.
    delivery_module.url = "github:logos-co/logos-delivery-module/v0.4.0";
    rln_module.follows = "delivery_module/rln_module";
  };

  outputs = inputs@{ logos-module-builder, ... }:
    logos-module-builder.lib.mkLogosModule {
      src = ./.;
      configFile = ./metadata.json;
      flakeInputs = inputs;
    };
}
