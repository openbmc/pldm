#pragma once

#include <nlohmann/json.hpp>

#include <cstdint>
#include <limits>
#include <optional>
#include <string>

namespace pldm
{
namespace oem_nvidia
{

/** @brief Get a string field of an inventory document entry
 *
 *  @param[in] object - the JSON object of the entry
 *  @param[in] key - the field name
 *
 *  @return the value, or std::nullopt when the field is missing, is not a
 *          string or is empty
 */
inline std::optional<std::string> getInventoryString(
    const nlohmann::json& object, const char* key)
{
    auto it = object.find(key);
    if (it == object.end() || !it->is_string())
    {
        return std::nullopt;
    }

    auto value = it->get<std::string>();
    if (value.empty())
    {
        return std::nullopt;
    }
    return value;
}

/** @brief Get an unsigned integer field of an inventory document entry
 *
 *  @tparam T - the unsigned type the value has to fit
 *  @param[in] object - the JSON object of the entry
 *  @param[in] key - the field name
 *
 *  @return the value, or std::nullopt when the field is missing, is not an
 *          unsigned integer or does not fit T
 */
template <typename T>
std::optional<T> getInventoryUnsigned(const nlohmann::json& object,
                                      const char* key)
{
    auto it = object.find(key);
    if (it == object.end() || !it->is_number_unsigned())
    {
        return std::nullopt;
    }

    auto value = it->get<uint64_t>();
    if (value > std::numeric_limits<T>::max())
    {
        return std::nullopt;
    }
    return static_cast<T>(value);
}

} // namespace oem_nvidia
} // namespace pldm
