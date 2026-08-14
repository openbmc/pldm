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
    const ComponentImageInfo& c)
{
    return {c.componentClassification,
            c.componentIdentifier,
            c.compComparisonStamp,
            c.componentOptions,
            c.requestedComponentActivationMethod,
            pkg::CompImage{c.componentLocation.ptr, c.componentLocation.length},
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

static pkg::DownstreamDeviceIDRecord convertDownstreamDeviceIDRecord(
    const DownstreamDeviceIDRecord& d)
{
    base::Descriptors recordDescriptors;
    for (const auto& [k, v] : d.downstreamDeviceRecordDescriptors)
    {
        recordDescriptors.insert({k, convertDescriptor(*v)});
    }

    return {d.downstreamDeviceUpdateOptionFlags,
            d.downstreamDeviceApplicableComponents,
            d.downstreamDeviceSelfContainedActivationMinVersionString,
            d.downstreamDeviceSelfContainedActivationMinVersionComparisonStamp,
            recordDescriptors,
            d.downstreamDevicePackageData};
}

const static PackagePin currentPin = PackagePin::v1_3_0;

static bool validateComponentImages(const Package& package)
{
    constexpr size_t useComponentComparisonStampBit = 1;
    for (const auto& component : package.componentImageInformation)
    {
        if (component.componentLocation.length == 0)
        {
            error("ComponentSize is zero");
            return false;
        }
        if (!component.componentOptions.test(useComponentComparisonStampBit) &&
            component.compComparisonStamp !=
                PLDM_FWUP_INVALID_COMPONENT_COMPARISON_TIMESTAMP)
        {
            error(
                "ComponentComparisonStamp is set without UseComponentComparisonStamp");
            return false;
        }
    }

    return true;
}

void pkg::PackageParser::parse(std::span<const uint8_t> pkgHdr)
{
    auto expected = pldm::fw_update::PackageParser::parse(pkgHdr, currentPin);

    if (!expected.has_value())
    {
        error("Package parsing failed: {ERR}, RC = {RC}", "ERR",
              expected.error().msg, "RC", expected.error().rc.value_or(0));
        throw InternalFailure();
    }

    // Only used to populate the members below. The component image views point
    // into pkgHdr, not into the package, so it does not have to be kept alive.
    const std::unique_ptr<Package> package = std::move(expected.value());

    if (!validateComponentImages(*package))
    {
        throw InternalFailure();
    }

    // populate member variables
    for (const pldm::fw_update::ComponentImageInfo& cii :
         package->componentImageInformation)
    {
        componentImageInfos.emplace_back(convertComponentImageInfo(cii));
    }

    for (const pldm::fw_update::FirmwareDeviceIDRecord& fdir :
         package->firmwareDeviceIdRecords)
    {
        fwDeviceIDRecords.emplace_back(convertFirmwareDeviceIDRecord(fdir));
    }

    for (const pldm::fw_update::DownstreamDeviceIDRecord& ddir :
         package->downstreamDeviceIdRecords)
    {
        downstreamDeviceIDRecords.emplace_back(
            convertDownstreamDeviceIDRecord(ddir));
    }

    pkgVersion = package->packageHeaderInformation->packageVersionString;
}

std::unique_ptr<pkg::PackageParser> pkg::PackageParser::parsePkgHeader(
    std::span<const uint8_t> pkgHdr)
{
    auto res = std::make_unique<PackageParser>();

    res->parse(pkgHdr);

    return res;
}

} // namespace fw_update

} // namespace pldm
