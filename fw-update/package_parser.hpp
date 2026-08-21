#pragma once

#include "common/types.hpp"

#include <libpldm/firmware_update.h>

#include <libpldm++/firmware_update.hpp>

#include <cstdint>
#include <memory>
#include <vector>

namespace pldm
{

namespace fw_update
{

namespace pkg
{

/** @class PackageParser
 *
 *  PackageParser is the class for parsing the PLDM firmware update package.
 */
class PackageParser
{
  public:
    explicit PackageParser() {}
    PackageParser(const PackageParser&) = delete;
    PackageParser(PackageParser&&) = default;
    PackageParser& operator=(const PackageParser&) = delete;
    PackageParser& operator=(PackageParser&&) = delete;
    ~PackageParser() = default;

    /** @brief Get firmware device ID records from the package
     *
     *  @return if parsing the package is successful, return firmware device ID
     *          records
     */
    const pkg::FirmwareDeviceIDRecords& getFwDeviceIDRecords() const
    {
        return fwDeviceIDRecords;
    }

    /** @brief Get component image information from the package
     *
     *  @return if parsing the package is successful, return component image
     *          information
     */
    const pkg::ComponentImageInfos& getComponentImageInfos() const
    {
        return componentImageInfos;
    }

    /** @brief Package version string */
    std::string pkgVersion;

    /** @brief Parse the package header information
     *
     *  @param[in] pkgHdrInfo - package header information section in the
     * package
     *
     *  @return On success return the PackageParser for the header format
     * version, on failure throws exception
     */
    static std::unique_ptr<PackageParser> parsePkgHeader(
        std::vector<uint8_t>& pkgHdr);

  private:
    /** @brief Parse the firmware update package
     *
     *  @param[in] pkgHdr - Package
     *
     *  @note Throws exception is parsing fails
     */
    void parse(const std::vector<uint8_t>& pkgHdr);

    /** @brief Firmware Device ID Records in the package */
    pkg::FirmwareDeviceIDRecords fwDeviceIDRecords;

    /** @brief Component Image Information in the package */
    pkg::ComponentImageInfos componentImageInfos;
};

} // namespace pkg

} // namespace fw_update

} // namespace pldm
