#pragma once

namespace cloudAccountBrand
{
#ifdef ATMOSVPN_CLOUDCOMPUTE_ACCOUNT
    constexpr auto id = "cloudcompute";
    constexpr auto name = "CloudCompute";
    constexpr auto origin = "https://app.cloudcompute.ru";
    constexpr auto website = "https://cloudcompute.ru/";
#else
    constexpr auto id = "atmoscompute";
    constexpr auto name = "AtmosCompute";
    constexpr auto origin = "https://app.atmoscompute.com";
    constexpr auto website = "https://atmoscompute.com/";
#endif
}
