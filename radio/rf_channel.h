// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// The vendor tone uses channel 14 before direct PLL tuning to the LTE carrier.
#define RF_CHANNEL 14u
#define RF_CARRIER_MHZ 2500u
#define RF_CENTER_HZ (RF_CARRIER_MHZ * 1000000u)
