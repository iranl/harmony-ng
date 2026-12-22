/* Activity icon keyword mapping shared by the Hub push and the Logitech import.
   Build and run: cc -Ipayload/source tests/test_activity_icons.c -o /tmp/t && /tmp/t */
#include "rf_proto.h"
#include <stdio.h>

static int failures;

static void expect(const char *icon, const char *name, const char *type, const char *want) {
    const char *got = rf_activity_icon_keyword(rf_activity_icon_type(icon, name, type));
    if (strcmp(got, want) != 0) {
        printf("FAIL icon=%s name=%s type=%s: got %s, want %s\n",
               icon ? icon : "(null)", name ? name : "(null)", type ? type : "(null)", got, want);
        failures++;
    }
}

int main(void) {
    /* Every keyword, bare and as the web UI's "<keyword>.png", maps to itself */
    for (uint8_t t = 1; t <= RF_ACTIVITY_ICON_COUNT; t++) {
        char png[32];
        const char *kw = rf_activity_icon_keyword(t);
        snprintf(png, sizeof(png), "%s.png", kw);
        expect(kw, "Zzz", "", kw);
        expect(png, "Zzz", "", kw);
    }

    /* Stock Logitech images saved by older web UIs */
    expect("0F40F257-68C8-4F24-9561-3CB3441DA395.png", "Watch TV", "", "apple");
    expect("72D0AAB4-2ED8-4644-84D2-0031BDAE356E_small.png", "Watch TV", "", "music");
    expect("/assets/icons/9d24eb35-468b-4148-a6a2-bb764aa9609c_smallon.png", "x", "", "switch");

    /* An icon that names nothing falls back to the activity name, then its type, then TV */
    expect("A1164C5F-1D7A-4B7F-BBEC-E9F5ACF303B7_small.png", "Listen to Music", "", "music");
    expect(NULL, "Kitchen", "VirtualTelevisionN", "watchtv");
    expect(NULL, "Kitchen", "Den", "watchtv");

    /* Brand and word-boundary cases */
    expect(NULL, "Apple TV", "", "apple");
    expect(NULL, "Apple Music", "", "music");
    expect(NULL, "Play PS5", "PlayGame", "ps");
    expect(NULL, "PS5", "", "ps");
    expect(NULL, "Smart TV Apps", "", "smarttv");
    expect(NULL, "Upstairs Apps", "", "watchtv");
    expect(NULL, "Lamp", "", "light");
    expect(NULL, "Lamps", "", "light");
    expect(NULL, "Office", "", "watchtv");
    expect(NULL, "Fireplace", "", "fireplace");
    expect(NULL, "Fire TV", "", "firetv");
    expect(NULL, "Smart Lights", "", "light");
    expect(NULL, "PowerOff", "", "power");
    expect(NULL, "Kitchen", "VirtualDvd", "bluray");

    /* Keywords added after the original 17, and the words they must not take over */
    expect(NULL, "Movie Night", "", "movie");
    expect(NULL, "Good Night", "", "night");
    expect(NULL, "Night Light", "", "light");
    expect(NULL, "Netflix", "", "netflix");
    expect(NULL, "Projector TV", "", "projector");
    expect(NULL, "Satellite TV", "", "satellite");
    expect(NULL, "Soundbar Audio", "", "soundbar");
    expect(NULL, "Vinyl", "", "hifi");
    expect(NULL, "Ceiling Fan", "", "fan");
    expect(NULL, "Fantasy Films", "", "watchtv");
    expect(NULL, "Wake Up", "", "sunrise");

    /* Device icon cases from WebUI / Android */
    expect("shield.png", "Shield TV", "MediaStreamer", "shield");
    expect("xbox.png", "Xbox Series X", "GameConsole", "xbox");
    expect("sonos.png", "Living Room Sonos", "AudioSystem", "sonos");
    expect("heos.png", "Denon AVR", "StereoReceiver", "receiver");
    expect("bulb.png", "Hue Lamp", "Light", "light");
    expect("tv.png", "LG OLED", "Television", "watchtv");
    expect(NULL, "Apple TV", "MediaStreamer", "apple");
    expect(NULL, "Denon AVR-X2700H", "StereoReceiver", "receiver");
    expect(NULL, "PlayStation 5", "GameConsole", "ps");
    expect(NULL, "Nintendo Switch", "GameConsole", "switch");
    expect(NULL, "Roku Ultra", "MediaStreamer", "roku");

    /* "switch" names the console as the first word or with "nintendo", not after another word
       (#809) */
    expect(NULL, "Switch", "", "switch");
    expect(NULL, "Switch 2", "", "switch");
    expect(NULL, "Switch OLED", "", "switch");
    expect(NULL, "Switch Lite", "", "switch");
    expect("switch.v2", "Zzz", "", "switch");
    expect(NULL, "KVM Switch", "", "watchtv");
    expect(NULL, "Nintendo", "", "switch");
    expect("switch_small.png", "Zzz", "", "switch");
    expect(NULL, "HDMI Switch", "", "watchtv");
    expect(NULL, "Switchboard", "", "watchtv");
    expect(NULL, "Shelly 1 Gen4 - Pedonale Switch Pedonale", "", "watchtv");
    expect("switches.png", "Zzz", "", "watchtv");
    expect(NULL, "Light Switch", "", "light");

    /* rf_activity_icon_from_icon distinguishes explicit icon strings from fallback (#847) */
    if (rf_activity_icon_from_icon("generic.png") != 0 ||
        rf_activity_icon_from_icon("Default") != 0 ||
        rf_activity_icon_from_icon("dvd.png") != 19 ||
        rf_activity_icon_from_icon("switch.png") != 7 ||
        rf_activity_icon_from_icon("3BF99E7B-9904-4AFA-8D3D-7337CD8E9BFD_small.png") != 1 ||
        rf_activity_icon_from_icon("A1164C5F-1D7A-4B7F-BBEC-E9F5ACF303B7_small.png") != 0) {
        printf("FAIL rf_activity_icon_from_icon checks\n");
        failures++;
    }

    if (failures) return 1;
    printf("ALL ICON MAPPING TESTS PASSED!\n");
    return 0;
}
