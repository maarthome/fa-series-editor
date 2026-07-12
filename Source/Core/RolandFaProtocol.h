#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <stdexcept>
#include <string_view>
#include <variant>
#include <vector>

namespace fa07::protocol {

using Byte = std::uint8_t;
using Bytes = std::vector<Byte>;

inline constexpr Byte kSysExStart = 0xF0;
inline constexpr Byte kSysExEnd = 0xF7;
inline constexpr Byte kRolandManufacturerId = 0x41;
inline constexpr Byte kDefaultDeviceId = 0x10;
inline constexpr Byte kBroadcastDeviceId = 0x7F;
inline constexpr std::array<Byte, 3> kFaModelId { 0x00, 0x00, 0x77 };

// Roland addresses and sizes are four big-endian base-128 digits. Each MIDI
// data byte therefore contains exactly seven significant bits.
class Address final {
public:
    static constexpr std::uint32_t maxValue = 0x0FFFFFFFu;

    constexpr Address() noexcept = default;

    constexpr Address(Byte msb, Byte upperMiddle, Byte lowerMiddle, Byte lsb)
        : bytes_ { msb, upperMiddle, lowerMiddle, lsb }
    {
        validate(bytes_);
    }

    explicit constexpr Address(std::array<Byte, 4> bytes)
        : bytes_(bytes)
    {
        validate(bytes_);
    }

    [[nodiscard]] static constexpr Address fromValue(std::uint32_t value)
    {
        if (value > maxValue)
            throw std::out_of_range("FA address exceeds four 7-bit bytes");

        return Address {
            static_cast<Byte>((value >> 21u) & 0x7Fu),
            static_cast<Byte>((value >> 14u) & 0x7Fu),
            static_cast<Byte>((value >> 7u) & 0x7Fu),
            static_cast<Byte>(value & 0x7Fu)
        };
    }

    [[nodiscard]] constexpr const std::array<Byte, 4>& bytes() const noexcept
    {
        return bytes_;
    }

    [[nodiscard]] constexpr Byte operator[](std::size_t index) const noexcept
    {
        return bytes_[index];
    }

    [[nodiscard]] constexpr std::uint32_t value() const noexcept
    {
        return (static_cast<std::uint32_t>(bytes_[0]) << 21u)
            | (static_cast<std::uint32_t>(bytes_[1]) << 14u)
            | (static_cast<std::uint32_t>(bytes_[2]) << 7u)
            | static_cast<std::uint32_t>(bytes_[3]);
    }

    [[nodiscard]] constexpr Address advancedBy(std::uint32_t amount) const
    {
        if (amount > maxValue - value())
            throw std::overflow_error("FA address addition overflow");

        return fromValue(value() + amount);
    }

    [[nodiscard]] friend constexpr Address operator+(Address address, std::uint32_t amount)
    {
        return address.advancedBy(amount);
    }

    friend constexpr bool operator==(const Address&, const Address&) noexcept = default;

private:
    static constexpr void validate(const std::array<Byte, 4>& bytes)
    {
        for (const auto byte : bytes) {
            if (byte > 0x7F)
                throw std::invalid_argument("FA address contains a non-7-bit byte");
        }
    }

    std::array<Byte, 4> bytes_ {};
};

enum class FaModel : Byte {
    Fa06 = 0x00,
    Fa08 = 0x01,
    Fa07 = 0x02
};

struct IdentityRequest final {
    Byte deviceId {};

    friend bool operator==(const IdentityRequest&, const IdentityRequest&) = default;
};

struct IdentityReply final {
    Byte deviceId {};
    FaModel model { FaModel::Fa06 };
    Byte firmwareRevisionCode {};

    [[nodiscard]] bool isFa07() const noexcept { return model == FaModel::Fa07; }

    friend bool operator==(const IdentityReply&, const IdentityReply&) = default;
};

struct Rq1Message final {
    Byte deviceId {};
    Address address {};
    Address size {};

    friend bool operator==(const Rq1Message&, const Rq1Message&) = default;
};

struct Dt1Message final {
    Byte deviceId {};
    Address address {};
    Bytes data {};

    friend bool operator==(const Dt1Message&, const Dt1Message&) = default;
};

using Message = std::variant<IdentityRequest, IdentityReply, Rq1Message, Dt1Message>;

enum class ParseError {
    None,
    Truncated,
    InvalidStart,
    InvalidEnd,
    HighBitSet,
    UnexpectedLength,
    UnsupportedManufacturer,
    UnsupportedMessage,
    InvalidDeviceId,
    InvalidModelId,
    InvalidIdentityReply,
    InvalidChecksum,
    EmptyData,
    ZeroSize
};

struct ParseResult final {
    std::optional<Message> message {};
    ParseError error { ParseError::None };

    [[nodiscard]] explicit operator bool() const noexcept
    {
        return message.has_value() && error == ParseError::None;
    }
};

// Checksum over address + data (DT1) or address + size (RQ1).
[[nodiscard]] Byte rolandChecksum(std::span<const Byte> bytes) noexcept;

[[nodiscard]] Bytes buildIdentityRequest(Byte deviceId = kBroadcastDeviceId);
[[nodiscard]] Bytes buildIdentityReply(
    Byte deviceId,
    FaModel model,
    Byte firmwareRevisionCode);
[[nodiscard]] Bytes buildRq1(Byte deviceId, Address address, Address size);
[[nodiscard]] Bytes buildDt1(Byte deviceId, Address address, std::span<const Byte> data);

[[nodiscard]] ParseResult parse(std::span<const Byte> frame);
[[nodiscard]] std::string_view parseErrorMessage(ParseError error) noexcept;

} // namespace fa07::protocol
