#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

using String = std::string;

// Host tests move this clock forward by hand.
inline unsigned long authorizationTestNowMs = 0;
inline unsigned long millis() { return authorizationTestNowMs; }
