#include "Core/RolandFantomProtocol.h"

#include <algorithm>
#include <iterator>
#include <utility>

namespace fantom0::protocol {
namespace {

constexpr Byte kUniversalNonRealtime = 0x7E;
constexpr Byte kGeneralInformation = 0x06;
constexpr Byte kIdentityRequest = 0x01;
constexpr Byte kIdentityReply = 0x02;
constexpr Byte kRq1Command = 0x11;
constexpr Byte kDt1Command = 0x12;

// F0, manufacturer, device, four model-ID bytes, command, then the address.
constexpr std::size_t kCommandIndex = 3 + kFantomModelId.size();
constexpr std::size_t kAddressIndex = kCommandIndex + 1;
constexpr std::size_t kDataIndex = kAddressIndex + 4;

[[nodiscard]] constexpr bool isIdentityTargetDeviceId(Byte deviceId) noexcept
{
    return (deviceId >= 0x10 && deviceId <= 0x1F)
        || deviceId == kBroadcastDeviceId;
}

[[nodiscard]] constexpr bool isIdentityReplyDeviceId(Byte deviceId) noexcept
{
    return deviceId >= 0x10 && deviceId <= 0x1F;
}

[[nodiscard]] constexpr bool isRq1DeviceId(Byte deviceId) noexcept
{
    return isIdentityTargetDeviceId(deviceId);
}

// The FANTOM's transmitted DT1 definition permits 00-1F and 7F.
[[nodiscard]] constexpr bool isDt1DeviceId(Byte deviceId) noexcept
{
    return deviceId <= 0x1F || deviceId == kBroadcastDeviceId;
}

[[nodiscard]] bool containsHighBit(std::span<const Byte> frame) noexcept
{
    if (frame.size() <= 1)
        return false;

    const auto payloadEnd = frame.back() == kSysExEnd ? frame.size() - 1 : frame.size();
    return std::any_of(frame.begin() + 1,
                       frame.begin() + static_cast<std::ptrdiff_t>(payloadEnd),
                       [](Byte byte) { return byte > 0x7F; });
}

[[nodiscard]] ParseResult failure(ParseError error)
{
    return { std::nullopt, error };
}

[[nodiscard]] ParseResult success(Message message)
{
    return { std::move(message), ParseError::None };
}

void appendAddress(Bytes& frame, Address address)
{
    const auto& bytes = address.bytes();
    frame.insert(frame.end(), bytes.begin(), bytes.end());
}

void requireSevenBitData(std::span<const Byte> data)
{
    if (std::any_of(data.begin(), data.end(), [](Byte byte) { return byte > 0x7F; }))
        throw std::invalid_argument("SysEx data contains a non-7-bit byte");
}

[[nodiscard]] ParseResult parseUniversal(std::span<const Byte> frame)
{
    if (frame.size() < 5)
        return failure(ParseError::Truncated);

    if (frame[3] != kGeneralInformation)
        return failure(ParseError::UnsupportedMessage);

    if (frame[4] == kIdentityRequest) {
        constexpr std::size_t expectedSize = 6;
        if (frame.size() < expectedSize)
            return failure(ParseError::Truncated);
        if (frame.size() > expectedSize)
            return failure(ParseError::UnexpectedLength);
        if (frame.back() != kSysExEnd)
            return failure(ParseError::InvalidEnd);
        if (!isIdentityTargetDeviceId(frame[2]))
            return failure(ParseError::InvalidDeviceId);

        return success(IdentityRequest { frame[2] });
    }

    if (frame[4] == kIdentityReply) {
        constexpr std::size_t expectedSize = 15;
        if (frame.size() < expectedSize)
            return failure(ParseError::Truncated);
        if (frame.size() > expectedSize)
            return failure(ParseError::UnexpectedLength);
        if (frame.back() != kSysExEnd)
            return failure(ParseError::InvalidEnd);
        if (!isIdentityReplyDeviceId(frame[2]))
            return failure(ParseError::InvalidDeviceId);
        if (frame[5] != kRolandManufacturerId)
            return failure(ParseError::UnsupportedManufacturer);

        // Roland does not publish the FANTOM-0 Identity Reply, so no family or
        // member byte is rejected here. The bytes are reported verbatim and the
        // device is confirmed by a Temporary Scene read instead.
        return success(IdentityReply {
            frame[2],
            { frame[6], frame[7] },
            { frame[8], frame[9] },
            { frame[10], frame[11], frame[12], frame[13] } });
    }

    return failure(ParseError::UnsupportedMessage);
}

[[nodiscard]] ParseResult parseRoland(std::span<const Byte> frame)
{
    if (frame.size() < 8)
        return failure(ParseError::Truncated);
    if (frame[1] != kRolandManufacturerId)
        return failure(ParseError::UnsupportedManufacturer);
    if (!std::equal(kFantomModelId.begin(), kFantomModelId.end(), frame.begin() + 3))
        return failure(ParseError::InvalidModelId);

    if (frame[kCommandIndex] == kRq1Command) {
        constexpr std::size_t expectedSize = 18;
        if (frame.size() < expectedSize)
            return failure(ParseError::Truncated);
        if (frame.size() > expectedSize)
            return failure(ParseError::UnexpectedLength);
        if (frame.back() != kSysExEnd)
            return failure(ParseError::InvalidEnd);
        if (!isRq1DeviceId(frame[2]))
            return failure(ParseError::InvalidDeviceId);

        const Address address { std::array<Byte, 4> {
            frame[kAddressIndex], frame[kAddressIndex + 1],
            frame[kAddressIndex + 2], frame[kAddressIndex + 3] } };
        const Address size { std::array<Byte, 4> {
            frame[kAddressIndex + 4], frame[kAddressIndex + 5],
            frame[kAddressIndex + 6], frame[kAddressIndex + 7] } };
        if (rolandChecksum(frame.subspan(kAddressIndex, 8)) != frame[kAddressIndex + 8])
            return failure(ParseError::InvalidChecksum);
        if (size.value() == 0)
            return failure(ParseError::ZeroSize);

        return success(Rq1Message { frame[2], address, size });
    }

    if (frame[kCommandIndex] == kDt1Command) {
        // Fourteen bytes can carry the header, address, checksum and EOX but no
        // data. Distinguish that malformed packet from a genuinely truncated one.
        constexpr std::size_t emptyPacketSize = 14;
        if (frame.size() < emptyPacketSize)
            return failure(ParseError::Truncated);
        if (frame.size() == emptyPacketSize)
            return frame.back() == kSysExEnd
                ? failure(ParseError::EmptyData)
                : failure(ParseError::Truncated);
        if (frame.back() != kSysExEnd)
            return failure(ParseError::InvalidEnd);
        if (!isDt1DeviceId(frame[2]))
            return failure(ParseError::InvalidDeviceId);

        const Address address { std::array<Byte, 4> {
            frame[kAddressIndex], frame[kAddressIndex + 1],
            frame[kAddressIndex + 2], frame[kAddressIndex + 3] } };
        const auto checksumIndex = frame.size() - 2;
        if (rolandChecksum(frame.subspan(kAddressIndex, checksumIndex - kAddressIndex))
            != frame[checksumIndex])
            return failure(ParseError::InvalidChecksum);

        Bytes data(frame.begin() + static_cast<std::ptrdiff_t>(kDataIndex),
                   frame.begin() + static_cast<std::ptrdiff_t>(checksumIndex));
        return success(Dt1Message { frame[2], address, std::move(data) });
    }

    return failure(ParseError::UnsupportedMessage);
}

} // namespace

Byte rolandChecksum(std::span<const Byte> bytes) noexcept
{
    std::uint32_t sum = 0;
    for (const auto byte : bytes)
        sum += byte;

    return static_cast<Byte>((0x80u - (sum & 0x7Fu)) & 0x7Fu);
}

Bytes buildIdentityRequest(Byte deviceId)
{
    if (!isIdentityTargetDeviceId(deviceId))
        throw std::invalid_argument("invalid Identity Request device ID");

    return { kSysExStart, kUniversalNonRealtime, deviceId,
             kGeneralInformation, kIdentityRequest, kSysExEnd };
}

Bytes buildIdentityReply(
    Byte deviceId,
    std::array<Byte, 2> familyCode,
    std::array<Byte, 2> familyNumber,
    std::array<Byte, 4> softwareRevision)
{
    if (!isIdentityReplyDeviceId(deviceId))
        throw std::invalid_argument("invalid Identity Reply device ID");

    Bytes frame {
        kSysExStart, kUniversalNonRealtime, deviceId,
        kGeneralInformation, kIdentityReply,
        kRolandManufacturerId
    };
    frame.insert(frame.end(), familyCode.begin(), familyCode.end());
    frame.insert(frame.end(), familyNumber.begin(), familyNumber.end());
    frame.insert(frame.end(), softwareRevision.begin(), softwareRevision.end());
    requireSevenBitData(std::span<const Byte>(frame).subspan(6));
    frame.push_back(kSysExEnd);
    return frame;
}

Bytes buildRq1(Byte deviceId, Address address, Address size)
{
    if (!isRq1DeviceId(deviceId))
        throw std::invalid_argument("invalid RQ1 device ID");
    if (size.value() == 0)
        throw std::invalid_argument("RQ1 size must be non-zero");

    Bytes frame { kSysExStart, kRolandManufacturerId, deviceId,
                  kFantomModelId[0], kFantomModelId[1], kFantomModelId[2], kFantomModelId[3],
                  kRq1Command };
    appendAddress(frame, address);
    appendAddress(frame, size);
    frame.push_back(rolandChecksum(std::span<const Byte>(frame).subspan(kAddressIndex, 8)));
    frame.push_back(kSysExEnd);
    return frame;
}

Bytes buildDt1(Byte deviceId, Address address, std::span<const Byte> data)
{
    // A generated DT1 is addressed to the instrument, whose receive-side range
    // is 10-1F or broadcast 7F. Parsing remains wider because transmitted DT1
    // packets officially permit 00-1F and 7F.
    if (!isIdentityTargetDeviceId(deviceId))
        throw std::invalid_argument("invalid DT1 device ID");
    if (data.empty())
        throw std::invalid_argument("DT1 data must be non-empty");
    requireSevenBitData(data);

    Bytes frame { kSysExStart, kRolandManufacturerId, deviceId,
                  kFantomModelId[0], kFantomModelId[1], kFantomModelId[2], kFantomModelId[3],
                  kDt1Command };
    frame.reserve(kDataIndex + 2 + data.size());
    appendAddress(frame, address);
    frame.insert(frame.end(), data.begin(), data.end());
    frame.push_back(rolandChecksum(std::span<const Byte>(frame).subspan(kAddressIndex)));
    frame.push_back(kSysExEnd);
    return frame;
}

ParseResult parse(std::span<const Byte> frame)
{
    if (frame.size() < 2)
        return failure(ParseError::Truncated);
    if (frame.front() != kSysExStart)
        return failure(ParseError::InvalidStart);
    if (containsHighBit(frame))
        return failure(ParseError::HighBitSet);
    if (frame.size() < 3)
        return failure(ParseError::Truncated);

    if (frame[1] == kUniversalNonRealtime)
        return parseUniversal(frame);

    return parseRoland(frame);
}

std::string_view parseErrorMessage(ParseError error) noexcept
{
    switch (error) {
    case ParseError::None: return "no error";
    case ParseError::Truncated: return "truncated SysEx frame";
    case ParseError::InvalidStart: return "missing SysEx start byte";
    case ParseError::InvalidEnd: return "missing SysEx end byte";
    case ParseError::HighBitSet: return "SysEx data byte has its high bit set";
    case ParseError::UnexpectedLength: return "unexpected SysEx frame length";
    case ParseError::UnsupportedManufacturer: return "unsupported manufacturer";
    case ParseError::UnsupportedMessage: return "unsupported SysEx message";
    case ParseError::InvalidDeviceId: return "invalid device ID";
    case ParseError::InvalidModelId: return "message is not for the FANTOM-06/07/08 family";
    case ParseError::InvalidIdentityReply: return "malformed Identity Reply";
    case ParseError::InvalidChecksum: return "invalid Roland checksum";
    case ParseError::EmptyData: return "DT1 message has no data";
    case ParseError::ZeroSize: return "RQ1 message requests zero bytes";
    }

    return "unknown parse error";
}

} // namespace fantom0::protocol
