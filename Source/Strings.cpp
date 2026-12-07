// FH De-Esser: Wörterbuch Englisch/Deutsch (Schlüssel, Englisch, Deutsch). Anleitung: PB Kit\I18N.md.
// Preset-Namen: Schlüssel = bisheriger deutscher Name (steht so in gespeicherten Projekten), nie ändern.
#include "PbI18n.h"

const pb::i18n::Table& pb::i18n::pluginStrings()
{
    static const Table table {
        // Parameter (Host und Editor). Mode-Einträge Vocal/Allround sind in beiden Sprachen gleich.
        { "param.mode",      "Mode",        "Mode" },
        { "param.threshold", "Threshold",   "Threshold" },
        { "param.range",     "Range",       "Range" },
        { "param.band",      "Process",     "Wirkung" },
        { "param.hp",        "High-Pass",   "High-Pass" },
        { "param.lp",        "Low-Pass",    "Low-Pass" },
        { "param.link",      "Stereo Link", "Stereo Link" },
        { "param.lookahead", "Lookahead",   "Lookahead" },
        { "param.listen",    "Listen",      "Abhören" },

        // Auswahl
        { "choice.band.whole", "Full",     "Ganz" },
        { "choice.band.band",  "Split",    "Band" },

        // Anzeige (Profi-Linie, ProEditor.h)
        { "label.listen",   "Listen",   "Abhören" },
        { "label.hp",       "HP",       "HP" },
        { "label.lp",       "LP",       "TP" },
        { "hint.drag",      "Drag the threshold in the history · drag HP and LP in the band",
                            "Threshold im Verlauf ziehen · HP und TP im Band ziehen" },
        { "tip.history",    "History: level of the sibilance band (area), gain reduction (from the top). Drag the threshold line or its chip",
                            "Verlauf: Pegel des Zischbands (Fläche), Absenkung (von oben). Threshold-Linie oder Chip ziehen" },
        { "tip.band",       "Detection band over the input spectrum: drag the HP and LP chips, double-click resets",
                            "Erkennungsband über dem Eingangsspektrum: HP- und TP-Chip ziehen, Doppelklick setzt zurück" },
        { "tip.meter",      "Gain reduction of the last moments",
                            "Absenkung der letzten Augenblicke" },
        { "tip.mode",       "Vocal: a single voice, sibilance relative to the whole signal. Allround: groups and mixes",
                            "Vocal: eine Stimme, Zischen im Verhältnis zum ganzen Signal. Allround: Gruppen und Mischungen" },
        { "tip.process",    "Full: the whole signal gets quieter. Split: only the band above the high-pass",
                            "Ganz: das ganze Signal wird leiser. Band: nur das Band über dem High-Pass" },
        { "tip.link",       "How much both channels react together",
                            "Wie stark beide Kanäle gemeinsam reagieren" },
        { "tip.lookahead",  "Reduction starts before the sibilant arrives (adds latency)",
                            "Absenkung setzt vor dem Zischlaut ein (erzeugt Latenz)" },
        { "tip.listen",     "Hear only what the detection hears",
                            "Nur das hören, was die Erkennung hört" },

        // Werks-Presets (Kategorie Gesang steht im Kit)
        { "Instrumente",               "Instruments",          "Instrumente" },
        { "Frauenstimme sanft",        "Female Vocal Gentle",  "Frauenstimme sanft" },
        { "Frauenstimme",              "Female Vocal",         "Frauenstimme" },
        { "Männerstimme sanft",        "Male Vocal Gentle",    "Männerstimme sanft" },
        { "Männerstimme",              "Male Vocal",           "Männerstimme" },
        { "Rap nach vorn",             "Rap Upfront",          "Rap nach vorn" },
        { "Scharfes Mikro hart",       "Harsh Mic Hard",       "Scharfes Mikro hart" },
        { "Becken glätten",            "Smooth Cymbals",       "Becken glätten" },
        { "Gitarrensaiten quietschen", "Guitar String Squeak", "Gitarrensaiten quietschen" },
        { "Mix-Zischen leicht",        "Light Mix Sibilance",  "Mix-Zischen leicht" },
        { "Master Höhen zähmen",       "Tame Master Highs",    "Master Höhen zähmen" },
    };
    return table;
}
