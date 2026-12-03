{
  description = "logos_tower_core: Logos Tower on gamekit";

  inputs = {
    # Basecamp 0.3.x: builder 0.3.1 (release tag).
    logos-module-builder.url = "github:logos-co/logos-module-builder/0.3.1";
    # Loaded with the game when installed (optional: it still loads without them):
    delivery_module.url = "github:logos-co/logos-delivery-module/v0.4.0-rc.4";
    rln_module.follows = "delivery_module/rln_module";
  };

  outputs = inputs@{ logos-module-builder, ... }:
    logos-module-builder.lib.mkLogosModule {
      src = ./.;
      configFile = ./metadata.json;
      flakeInputs = inputs;
    };
}
