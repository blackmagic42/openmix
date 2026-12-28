// Colours of the interface (owner: app): the values of src/styles.css.
#pragma once

#include "gfx/gfx.h"

namespace omapp::theme {

constexpr Color kBg = rgb(0x000000);
constexpr Color kBg2 = rgb(0x0a0c10);
constexpr Color kPanel = rgb(0x10131a);
constexpr Color kPanel2 = rgb(0x141822);
constexpr Color kPanel3 = rgb(0x1a1f2b);
constexpr Color kInset = rgb(0x08090d);
constexpr Color kDeckBg = rgb(0x0a0b0e);
constexpr Color kDeckBorder = rgb(0x17191e);
constexpr Color kBorder = rgba(0xffffff, 0.065f);
constexpr Color kBorder2 = rgba(0xffffff, 0.12f);
constexpr Color kHairline = rgba(0xffffff, 0.045f);

constexpr Color kText = rgb(0xdde2ee);
constexpr Color kDim = rgb(0x8b94ab);
constexpr Color kFaint = rgb(0x59627a);
constexpr Color kWhite = rgb(0xffffff);
constexpr Color kDark = rgb(0x0b0d12);  // text on a bright fill

constexpr Color kAccent = rgb(0x2d7df1);
constexpr Color kSelect = rgba(0x2fb9f5, 0.14f);
constexpr Color kHoverBlue = rgba(0x2fb9f5, 0.18f);
constexpr Color kDanger = rgb(0xff4d5e);
constexpr Color kRec = rgb(0xff3b4e);
constexpr Color kMaster = rgb(0xe97f16);
constexpr Color kGreen = rgb(0x4ade80);
constexpr Color kClash = rgb(0xffa94d);
constexpr Color kSoundCloud = rgb(0xff5500);
constexpr Color kStems = rgb(0xa06bff);
constexpr Color kVst = rgb(0xffb547);

constexpr Color kDeck[4] = {rgb(0x39c2ff), rgb(0xff9f43), rgb(0x5fe08a), rgb(0xff6b9d)};
constexpr Color kPlayer[4] = {rgb(0xc724ff), rgb(0xffe600), rgb(0xff1744), rgb(0x00ffd0)};
constexpr Color kCue[8] = {rgb(0xff3b30), rgb(0xff9500), rgb(0xffcc00), rgb(0x34c759),
                           rgb(0x5ac8fa), rgb(0x3b82f7), rgb(0xaf52de), rgb(0xff2d55)};

}  // namespace omapp::theme
