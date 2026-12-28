#include "phone/pages.h"

namespace omapp {

namespace {
#include "phone/pages.inc"
}  // namespace

std::string_view remotePage() { return kRemotePage; }
std::string_view guestPage() { return kGuestPage; }

}  // namespace omapp
