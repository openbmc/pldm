#include "package_parser.hpp"

#include "common/utils.hpp"

#include <libpldm/firmware_update.h>

#include <libpldm++/firmware_update.hpp>
#include <phosphor-logging/lg2.hpp>
#include <xyz/openbmc_project/Common/error.hpp>

#include <memory>
#include <utility>

PHOSPHOR_LOG2_USING;

namespace pldm
{

namespace fw_update
{

using InternalFailure =
    sdbusplus::xyz::openbmc_project::Common::Error::InternalFailure;

static pkg::ComponentImageInfo convertComponentImageInfo(
    const ComponentImageInfo& c, const uint8_t* pkgPtr)
{
    return {c.componentClassification,
            c.componentIdentifier,
            c.compComparisonStamp,
            c.componentOptions,
            c.requestedComponentActivationMethod,
            c.componentLocation.ptr - pkgPtr,
            c.componentLocation.length,
            c.componentVersion};
}

static std::variant<base::DescriptorData, base::VendorDefinedDescriptorInfo>
    convertDescriptor(const DescriptorData& dd)
{
    if (dd.vendorDefinedDescriptorTitle.has_value())
    {
        return base::VendorDefinedDescriptorInfo{
            dd.vendorDefinedDescriptorTitle.value(), dd.data};
    }
    return dd.data;
}

static pkg::FirmwareDeviceIDRecord convertFirmwareDeviceIDRecord(
    const FirmwareDeviceIDRecord& f)
{
    base::Descriptors recordDescriptors;
    for (const auto& [k, v] : f.recordDescriptors)
    {
        recordDescriptors.insert({k, convertDescriptor(*v)});
    }

    return {f.deviceUpdateOptionFlags, f.applicableComponents,
            f.componentImageSetVersionString, recordDescriptors,
            f.firmwareDevicePackageData};
}

const static PackagePin currentPin = PackagePin::v1;

void pkg::PackageParser::parse(const std::vector<uint8_t>& pkgHdr)
{
    auto expected = pldm::fw_update::PackageParser::parse(pkgHdr, currentPin);

    std::unique_ptr<Package> package;

    if (expected.has_value())
    {
        package = std::move(expected.value());
    }
    else
    {
        error("Package parsing failed: {ERR}", "ERR", expected.error().msg);
        throw InternalFailure();
    }

    // populate member variables

    const uint8_t* pkgPtr = pkgHdr.data();

    for (const pldm::fw_update::ComponentImageInfo& cii :
         package->componentImageInformation)
    {
        componentImageInfos.emplace_back(
            convertComponentImageInfo(cii, pkgPtr));
    }

    for (const pldm::fw_update::FirmwareDeviceIDRecord& fdir :
         package->firmwareDeviceIdRecords)
    {
        fwDeviceIDRecords.emplace_back(convertFirmwareDeviceIDRecord(fdir));
    }

    packageVersionString =
        package->packageHeaderInformation->packageVersionString;
}

std::unique_ptr<pkg::PackageParser> pkg::parsePkgHeader(
    std::vector<uint8_t>& pkgHdr)
{
    auto expected = pldm::fw_update::PackageParser::parse(pkgHdr, currentPin);

    if (!expected.has_value())
    {
        error("{ERR}, RC = {RC}", "ERR", expected.error().msg, "RC",
              expected.error().rc.value_or(0));
        return nullptr;
    }

    return std::make_unique<pkg::PackageParser>();
}

} // namespace fw_update

} // namespace pldm
