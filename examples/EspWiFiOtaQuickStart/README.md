# Signed application updates for an ESP WiFi product

This example adds the optional Blinker WiFi OTA receiver to a manual WiFi
product. Copy the example outside the library before editing it. Use a
Wi-Fi capable ESP32 board with two application slots and OTA metadata.
ESP8266 Core 3.1.2 is a source-only experiment with staging space and eboot
copy instead of slot rollback. Neither the example nor its compilation
changes the release profile or grants cloud trial access.

1. Fill the three placeholders in your copy of `UserConfig.h`. Without
   them the sketch does nothing. With them alone it runs the ordinary
   power property without opening an OTA listener.
2. For OTA choose a dedicated, unused GPIO that supports an internal pull-up.
   Check the exact board pinout. Avoid boot, flash, bus and reserved pins.
   Set `WIFI_OTA_BUTTON_PIN` to that pin and wire a momentary button to GND.
3. Generate `LocalOtaPolicy.h` beside your private sketch using the public
   key and current build sequence. See `docs/ESP_SIGNED_OTA.md` and
   `tools/signed-ota.cjs` in the matching source checkout for policy
   generation, signing, independent verification and delivery. Keep the
   private signing key on the signing machine. Regenerate the policy with
   the new sequence for every new application. A board without this
   receiver first needs an authorized initial installation.
4. On an isolated trusted network, release the button after WiFi connects,
   then hold it down for two seconds. One connection may arrive on TCP
   port 3233 within 60 seconds. Use the signed delivery tool only for the
   intended board and layout. A disconnect or timeout closes the window.
   Reconnecting WiFi or keeping the button pressed does not reopen it.
5. Check the delivery result. After staging, plan a normal restart and
   verify the running build and business functions. On an uncertain result,
   inspect the original attempt and boot state before any further action.
   Never treat a missing response as permission to resend. There is no
   automatic restart, health confirmation or watchdog rollback in this example.
