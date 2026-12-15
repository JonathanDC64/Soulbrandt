// Written for Demon's Souls. "Copy to my phone", a setup screen (docs/203 section 12, android_copy.hpp): looking for the
// phone on the USB cable, the copy with its bar, the phone to pick when there are several, and what the player does
// next, or one plain line when it did not work (and Try again). Cancel stops it (what is on the phone is kept: the
// next copy carries on). From the Android page and from setup's Ready for your phone page.
#pragma once

#include "android_copy.hpp"
#include "setup_page.hpp"

#include <memory>
#include <vector>

namespace ui {

class AndroidCopyWindow : public SetupPage {
public:
    AndroidCopyWindow();
    ~AndroidCopyWindow() override;

protected:
    std::vector<std::vector<Button*>> nav_lines() const override;
    void tick() override;
    void back() override;

private:
    void begin();  // a new Copier, looking for the phone
    void draw(const android_copy::Copier::Status& status);
    void draw_rail();
    void put(Rml::Element* element, std::string& shown, const std::string& text);

    Rml::Element* mBody = nullptr;
    Buttons mActions;
    std::unique_ptr<android_copy::Copier> mCopier;
    android_copy::Copier::Phase mShownPhase = android_copy::Copier::Phase::Idle;
    size_t mShownPhones = 0;
    bool mShownAnswered = false;
    std::string mShownPhone;
    Rml::Element* mPercent = nullptr;
    Rml::Element* mBytes = nullptr;
    Rml::Element* mFiles = nullptr;
    Rml::Element* mBar = nullptr;
    std::string mShownPercent, mShownBytes, mShownFiles;
};

// The screen over the documents up.
void open_android_copy();

}  // namespace ui
