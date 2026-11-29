// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 the OpenRAC contributors
//
// The keyboard and mouse's pages in the game's own pause menu, the same in every game: a row of the
// pause menu ("Keyb. and Mouse") opens the main page (the device, the mouse's settings, the camera's
// tilt, the key icons, the keys' preset, a page the game adds, Change keys and the reset). Change
// keys opens a page for each group of keys, where choosing an action takes the next key, mouse
// button or wheel notch for it (Escape keeps the one it had). Each change is the setting's, saved
// as the launcher's are, and read again at once. The port draws the pages in its copy of the game's
// own settings page (mod_ui.cpp, rac2/host/mod_pages.c); the game's file (game/<game>/
// keyboard_mouse) owns a PausePages and hands it the mod and what it adds.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "game/common/keyboard_mouse/controls.hpp"
#include "game/common/keyboard_mouse/core.hpp"
#include "openrac/mod.hpp"

namespace kbm {

class PausePages {
public:
    // What a game adds to the pages.
    struct Game {
        // The settings as the game last read them.
        const Settings* settings = nullptr;
        // Reads every setting again, after a change.
        void (*reread)(openrac::Mod& mod) = nullptr;
        // The game ("rac1", "rac2"): its pages list only its own settings and keys.
        std::string_view name;
        // The pause menu's row, as wide as the game's Options list leaves room for.
        const char* item = "Keyb. and Mouse";
        // A setting presets name besides the keys (controls::kPresetSettings), as it is now.
        std::string_view (*setting_now)(std::string_view key) = nullptr;
        // A page of the game's own, opened by a row after Keys: its title (nullptr for none), its
        // content as the settings are now, and a choice of it stepped to `value`.
        const char* extra = nullptr;
        openrac::UiContent (*extra_content)() = nullptr;
        void (*extra_change)(openrac::Mod& mod, int item, int value) = nullptr;
    };

    // The pages, and the pause menu's row that opens them, where the port has them.
    void add(openrac::Mod& mod, const Game& game) {
        mod_ = &mod;
        game_ = game;
        end_capture();
        quiet_ = false;
        pending_preset_ = -1;

        if (!mod.has_pause_items() || !mod.has_settings_set()) {
            return;
        }

        for (std::size_t g = 0; g < controls::kKeyPages.size(); ++g) {
            const controls::KeyPage& page = controls::kKeyPages[g];
            rows_[g].clear();

            for (std::size_t row = 0; row < page.count; ++row) {
                if (controls::game_has(game_.name, page.actions[row])) {
                    rows_[g].push_back(page.actions[row]);
                }
            }
        }

        try {
            main_ = mod.ui_page([this](const openrac::UiPage& page, const openrac::UiEvent& e) {
                main_event(page, e);
            });

            if (game_.extra != nullptr) {
                extra_ =
                    mod.ui_page([this](const openrac::UiPage& page, const openrac::UiEvent& e) {
                        extra_event(page, e);
                    });
            }

            keys_ = mod.ui_page([this](const openrac::UiPage& page, const openrac::UiEvent& e) {
                keys_event(page, e);
            });

            for (std::size_t g = 0; g < groups_.size(); ++g) {
                const int group = static_cast<int>(g);
                groups_[g] = mod.ui_page(
                    [this, group](const openrac::UiPage& page, const openrac::UiEvent& e) {
                        group_event(group, page, e);
                    },
                    OPENRAC_UI_OWN_BACK
                );
            }

            mod.ui_pause_item(game_.item, main_);
            // Its title from the start: the list's description of the row reads it.
            show(main_, main_content());
        } catch (const openrac::Error& e) {
            mod.warn(std::string("no keyboard and mouse page in the pause menu: ") + e.what());
        }
    }

    // Whether the keys and the mouse press nothing on the pad now: while a key is being taken, and
    // after until every key and button is up (else the key taken, held on, would do its own thing
    // in the menu: Tab closes the pause menu, Escape goes back).
    bool keys_quiet(const openrac_input& in) {
        if (capture_page_ >= 0) {
            return true;
        }

        quiet_ = quiet_ && controls::any_held(in);
        return quiet_;
    }

    // The rows of the main page, those after Keys moving down by one without the game's page.
    enum MainRow : int {
        kRowDevice,
        kRowSensitivity,
        kRowSensitivityY,
        kRowInvert,
        kRowTilt,
        kRowIcons,
        kRowPreset,
        kRowExtra,
    };

    // A choice of Off and On.
    static openrac::UiItem switch_of(const char* label, bool on) {
        return openrac::UiItem::choice_of(label, {"Off", "On"}, on ? 1u : 0u);
    }

    // A setting's steps, the value now chosen.
    static openrac::UiItem choice_of_steps(
        const char* label, const controls::Steps& steps, float value
    ) {
        controls::StepChoices c = controls::step_choices(steps, value);
        return openrac::UiItem::choice_of(label, std::move(c.labels), c.chosen);
    }

private:
    static constexpr std::uint32_t kAskReset = 1u;
    static constexpr std::uint32_t kAskPreset = 2u;

    const Settings& set() const { return *game_.settings; }

    int keys_row() const { return kRowExtra + (game_.extra != nullptr ? 1 : 0); }

    int reset_row() const { return keys_row() + 1; }

    std::string_view setting_now(std::string_view key) const {
        return game_.setting_now != nullptr ? game_.setting_now(key) : std::string_view();
    }

    int preset_now() const {
        return controls::preset_matching(
            set().binds, [this](std::string_view key) { return setting_now(key); }, game_.name
        );
    }

    void reread() {
        if (game_.reread != nullptr) {
            game_.reread(*mod_);
        }
    }

    // The page as the settings are now. A preset's row shows Custom first when the keys are as
    // none of them.
    openrac::UiContent main_content() const {
        openrac::UiContent c;
        c.title = "Keyboard and mouse";
        const Settings& s = set();
        const std::uint32_t device = s.prompt_device < 0 ? 0u : s.prompt_device == 1 ? 1u : 2u;
        c.items.push_back(
            openrac::UiItem::choice_of("Device", {"Auto", "Keyboard and mouse", "Gamepad"}, device)
        );
        c.items.push_back(
            choice_of_steps("Mouse sensitivity", controls::kSensitivitySteps, s.look.sensitivity)
        );
        c.items.push_back(choice_of_steps(
            "Vertical sensitivity", controls::kSensitivitySteps, s.look.sensitivity_y
        ));
        c.items.push_back(switch_of("Invert vertical", s.look.invert_y));
        c.items.push_back(
            openrac::UiItem::choice_of(
                "Camera tilt", {"Stays", "Levels out"}, s.look.pitch_holds ? 0u : 1u
            )
        );
        c.items.push_back(switch_of("Key icons", s.prompts));
        std::vector<std::string> presets;
        const int preset = preset_now();

        if (preset < 0) {
            presets.emplace_back("Custom");
        }

        for (const controls::Preset& p : controls::kPresets) {
            presets.emplace_back(p.name);
        }

        c.items.push_back(
            openrac::UiItem::choice_of(
                "Keys", std::move(presets), preset < 0 ? 0u : static_cast<std::uint32_t>(preset)
            )
        );

        if (game_.extra != nullptr) {
            c.items.push_back(openrac::UiItem::button(game_.extra));
        }

        c.items.push_back(openrac::UiItem::button("Change keys"));
        c.items.push_back(openrac::UiItem::button("Reset to defaults"));
        return c;
    }

    // The page of keys `group`, the row taking a key saying so.
    openrac::UiContent group_content(int group) const {
        const std::vector<Action>& rows = rows_[static_cast<std::size_t>(group)];
        openrac::UiContent c;
        c.title = controls::kKeyPages[static_cast<std::size_t>(group)].title;

        for (std::size_t row = 0; row < rows.size(); ++row) {
            const Action a = rows[row];
            const bool taking = capture_page_ == group && capture_row_ == static_cast<int>(row);
            c.items.push_back(
                openrac::UiItem::button(
                    std::string(controls::action_name(a)) + ": "
                    + (taking ? "press a key (Esc: keep)"
                              : controls::binds_label(set().binds.of(a)))
                )
            );
        }

        return c;
    }

    // Puts `content` on `page`, which the port refuses only for a page that is not the mod's.
    void show(const openrac::UiPage& page, const openrac::UiContent& content) const {
        try {
            page.set(content);
        } catch (const openrac::Error& e) {
            mod_->warn(std::string("the pause menu's page: ") + e.what());
        }
    }

    // Sets action `a`'s binds' setting.
    void write_binds(Action a, const Binds& binds) const {
        mod_->set_setting(kActions[static_cast<std::size_t>(a)].key, controls::binds_text(binds));
    }

    // Every action's keys, and the other settings presets name, as preset `p` has them (the game's
    // own: the port refuses another game's).
    void apply_preset(int p) const {
        const controls::Preset& preset = controls::kPresets[static_cast<std::size_t>(p)];

        for (int a = 0; a < kActionCount; ++a) {
            const auto action = static_cast<Action>(a);

            if (!controls::game_has(game_.name, action)) {
                continue;
            }

            mod_->set_setting(
                kActions[static_cast<std::size_t>(a)].key,
                std::string(controls::preset_text(preset, action))
            );
        }

        for (const controls::PresetValue& s : controls::kPresetSettings) {
            if (!controls::game_has(game_.name, s.key)) {
                continue;
            }

            mod_->set_setting(s.key, std::string(controls::preset_setting(preset, s.key)));
        }
    }

    // The keys and every setting the pages show back to their defaults.
    void reset_all() const {
        apply_preset(0);

        for (const controls::PresetValue& v : controls::kPageDefaults) {
            const std::string_view value = v.value;

            if (!controls::game_has(game_.name, v.key)) {
                continue;
            }

            if (value == "true" || value == "false") {
                mod_->set_setting(v.key, value == "true");
            } else if (value.find('.') != std::string_view::npos) {
                mod_->set_setting(v.key, std::stod(std::string(value)));
            } else {
                mod_->set_setting(v.key, std::string(value));
            }
        }
    }

    // No key being taken; the keys stay quiet until let go when one was.
    void end_capture() {
        quiet_ = quiet_ || capture_page_ >= 0;
        capture_page_ = -1;
        capture_row_ = -1;
        capture_armed_ = false;
    }

    // The page's events: a choice stepped is its setting's new value at once; Change keys opens
    // the keys' page; the reset and a preset over the player's own keys ask first.
    void main_event(const openrac::UiPage& page, const openrac::UiEvent& e) {
        if (e.is(OPENRAC_UI_SHOW)) {
            show(page, main_content());
            return;
        }

        if (e.is(OPENRAC_UI_CHOOSE)) {
            if (game_.extra != nullptr && e.item() == kRowExtra) {
                extra_.open();
            } else if (e.item() == keys_row()) {
                keys_.open();
            } else if (e.item() == reset_row()) {
                page.confirm("Every key and setting here to its default?", kAskReset);
            }

            return;
        }

        if (e.is(OPENRAC_UI_ANSWER)) {
            if (e.value() == 1 && e.tag() == kAskReset) {
                reset_all();
            } else if (e.value() == 1 && e.tag() == kAskPreset && pending_preset_ >= 0) {
                apply_preset(pending_preset_);
            }

            pending_preset_ = -1;
            reread();
            show(page, main_content());
            return;
        }

        if (!e.is(OPENRAC_UI_CHANGE)) {
            return;
        }

        const int v = e.value();
        const Settings& s = set();

        switch (e.item()) {
            case kRowDevice:
                mod_->set_setting(
                    "prompt_device",
                    std::string(
                        v == 0   ? "auto"
                        : v == 1 ? "keyboard"
                                 : "gamepad"
                    )
                );
                mod_->set_setting("mouse_with_gamepad", v != 2);
                break;
            case kRowSensitivity:
                mod_->set_setting(
                    "mouse_sensitivity",
                    controls::step_value(controls::kSensitivitySteps, s.look.sensitivity, v)
                );
                break;
            case kRowSensitivityY:
                mod_->set_setting(
                    "mouse_sensitivity_y",
                    controls::step_value(controls::kSensitivitySteps, s.look.sensitivity_y, v)
                );
                break;
            case kRowInvert:
                mod_->set_setting("invert_y", v == 1);
                break;
            case kRowTilt:
                mod_->set_setting("camera_tilt", std::string(v == 0 ? "hold" : "return"));
                break;
            case kRowIcons:
                mod_->set_setting("key_prompts", v == 1);
                break;
            case kRowPreset: {
                // From the player's own keys (Custom, the first choice) a preset asks first.
                const bool custom = preset_now() < 0;
                const int p = custom ? v - 1 : v;

                if (p < 0) {
                    break;
                }

                if (custom) {
                    pending_preset_ = p;
                    page.confirm(
                        std::string("Your keys as ")
                            + controls::kPresets[static_cast<std::size_t>(p)].name + "?",
                        kAskPreset
                    );
                    return;
                }

                apply_preset(p);
                break;
            }
            default:
                break;
        }

        reread();
        show(page, main_content());
    }

    // The game's page's events: a choice stepped is its setting's new value at once.
    void extra_event(const openrac::UiPage& page, const openrac::UiEvent& e) {
        if (e.is(OPENRAC_UI_SHOW)) {
            show(page, game_.extra_content());
            return;
        }

        if (!e.is(OPENRAC_UI_CHANGE)) {
            return;
        }

        game_.extra_change(*mod_, e.item(), e.value());
        reread();
        show(page, game_.extra_content());
    }

    // The keys' page: a row for each page of keys.
    void keys_event(const openrac::UiPage& page, const openrac::UiEvent& e) {
        if (e.is(OPENRAC_UI_SHOW)) {
            openrac::UiContent c;
            c.title = "Change keys";

            for (const controls::KeyPage& k : controls::kKeyPages) {
                c.items.push_back(openrac::UiItem::button(k.title));
            }

            show(page, c);
        } else if (e.is(OPENRAC_UI_CHOOSE) && e.item() >= 0
                   && e.item() < static_cast<int>(groups_.size())) {
            groups_[static_cast<std::size_t>(e.item())].open();
        }
    }

    // Each tick a key is being taken: once every key and button is up, the next one pressed is
    // the action's only bind, taken from any other action of its group; Escape keeps the one it
    // had.
    void capture_step(const openrac::UiPage& page, int group) {
        const openrac_input& in = *mod_->api().input();

        if (!capture_armed_) {
            capture_armed_ = !controls::any_held(in);
            return;
        }

        if (controls::escape_pressed(in)) {
            end_capture();
            show(page, group_content(group));
            return;
        }

        const int bind = controls::pressed_bind(in);

        if (bind == OPENRAC_BIND_NONE) {
            return;
        }

        const int row = capture_row_;
        const Action a = rows_[static_cast<std::size_t>(group)][static_cast<std::size_t>(row)];
        Bindings binds = set().binds;

        for (const Action changed : controls::give(binds, a, bind)) {
            write_binds(changed, binds.of(changed));
        }

        end_capture();
        reread();
        show(page, group_content(group));
        // The key may have moved the cursor (an arrow, the wheel): back to the row.
        page.set_cursor(row);
    }

    // A page of keys: choosing a row takes a key for its action (capture_step); while one is
    // being taken, Triangle (Escape) keeps the one it had instead of going back.
    void group_event(int group, const openrac::UiPage& page, const openrac::UiEvent& e) {
        const bool taking = capture_page_ == group;
        const int rows = static_cast<int>(rows_[static_cast<std::size_t>(group)].size());

        if (e.is(OPENRAC_UI_SHOW) || e.is(OPENRAC_UI_HIDE)) {
            end_capture();

            if (e.is(OPENRAC_UI_SHOW)) {
                show(page, group_content(group));
            }
        } else if (e.is(OPENRAC_UI_BACK)) {
            if (taking) {
                end_capture();
                show(page, group_content(group));
            } else {
                page.back();
            }
        } else if (e.is(OPENRAC_UI_CHOOSE) && !taking && e.item() >= 0 && e.item() < rows) {
            capture_page_ = group;
            capture_row_ = e.item();
            capture_armed_ = false;
            show(page, group_content(group));
        } else if (e.is(OPENRAC_UI_FRAME) && taking) {
            capture_step(page, group);
        }
    }

    openrac::Mod* mod_ = nullptr;
    Game game_;
    openrac::UiPage main_;
    openrac::UiPage extra_;
    openrac::UiPage keys_;
    std::array<openrac::UiPage, controls::kKeyPages.size()> groups_;
    // Each page of keys' actions, those the game has.
    std::array<std::vector<Action>, controls::kKeyPages.size()> rows_;
    // A key being taken: the page of keys and its row, -1 for none, and whether every key and
    // button has been let go since the press that chose the row (that press is not the one taken).
    int capture_page_ = -1;
    int capture_row_ = -1;
    bool capture_armed_ = false;
    // The keys press nothing until all are up (keys_quiet).
    bool quiet_ = false;
    // The preset a question waits on, -1 for none.
    int pending_preset_ = -1;
};

}  // namespace kbm
