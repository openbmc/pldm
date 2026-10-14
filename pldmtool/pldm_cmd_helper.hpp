#pragma once

#include "common/instance_id.hpp"
#include "common/utils.hpp"

#include <err.h>
#include <libpldm/base.h>
#include <libpldm/bios.h>
#include <libpldm/file.h>
#include <libpldm/firmware_update.h>
#include <libpldm/fru.h>
#include <libpldm/platform.h>
#include <libpldm/rde.h>
#include <libpldm/smbios.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <CLI/CLI.hpp>
#include <nlohmann/json.hpp>

#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <string>
#include <utility>

namespace pldmtool
{

namespace helper
{

constexpr uint8_t PLDM_ENTITY_ID = 8;
using ordered_json = nlohmann::ordered_json;

/** @brief print the input message if pldmverbose is enabled
 *
 *  @param[in]  pldmVerbose - verbosity flag - true/false
 *  @param[in]  msg         - message to print
 *  @param[in]  data        - data to print
 *
 *  @return - None
 */

template <class T>
void Logger(bool pldmverbose, const char* msg, const T& data)
{
    if (pldmverbose)
    {
        std::stringstream s;
        s << data;
        std::cout << msg << s.str() << std::endl;
    }
}

/** @brief Display in JSON format.
 *
 *  @param[in]  data - data to print in json
 *
 *  @return - None
 */
static inline void DisplayInJson(const ordered_json& data)
{
    std::cout << data.dump(4, ' ', false,
                           nlohmann::json::error_handler_t::replace)
              << std::endl;
}

/** @brief Add a range field of a numeric PDR to the JSON output
 *
 *  Integer formats are printed as integers and REAL32 as a float. The field
 *  is left out when the rangeFieldFormat is not a defined value.
 *
 *  @param[in,out] output - JSON object to add the field to
 *  @param[in] key - name of the field
 *  @param[in] format - rangeFieldFormat of the PDR owning the field
 *  @param[in] value - the range field to print
 */
inline void addRangeField(ordered_json& output, const std::string& key,
                          uint8_t format, const union_range_field_format& value)
{
    if (format == PLDM_RANGE_FIELD_FORMAT_REAL32)
    {
        output[key] = value.value_f32;
        return;
    }

    const double fieldValue = pldm::utils::getRangeFieldValue(format, value);
    if (std::isnan(fieldValue))
    {
        return;
    }
    output[key] = static_cast<int64_t>(fieldValue);
}

/**
 * @brief Maps numeric PLDM completion codes to human-readable strings
 *
 * @param[in] completionCode - Numeric PLDM completion code returned in response
 * @param[in] data - The JSON data to which the completion code is added.
 * @param[in] pldmType - PLDM type
 */
void fillCompletionCode(uint8_t completionCode, ordered_json& data,
                        uint8_t pldmType);

/** @brief MCTP socket read/receive
 *
 *  @param[in]  requestMsg - Request message to compare against loopback
 *              message received from mctp socket
 *  @param[out] responseMsg - Response buffer received from mctp socket
 *  @param[in]  pldmVerbose - verbosity flag - true/false
 *
 *  @return -   0 on success.
 *             -1 or -errno on failure.
 */
int mctpSockSendRecv(const std::vector<uint8_t>& requestMsg,
                     std::vector<uint8_t>& responseMsg, bool pldmVerbose);

class CommandInterface
{
  public:
    explicit CommandInterface(const char* type, const char* name,
                              CLI::App* app) :
        pldmType(type), commandName(name), mctp_eid(PLDM_ENTITY_ID),
        pldmVerbose(false), instanceId(0)
    {
        app->add_option("-m,--mctp_eid", mctp_eid, "MCTP endpoint ID");
        app->add_flag("-v, --verbose", pldmVerbose);
        app->add_option("-n, --retry-count", numRetries,
                        "Number of retry when PLDM request message is failed");
        app->callback([&]() { exec(); });
    }

    virtual ~CommandInterface() = default;

    virtual std::pair<int, std::vector<uint8_t>> createRequestMsg() = 0;

    virtual void parseResponseMsg(struct pldm_msg* responsePtr,
                                  size_t payloadLength) = 0;

    virtual void exec();

    int pldmSendRecv(std::vector<uint8_t>& requestMsg,
                     std::vector<uint8_t>& responseMsg);

    /**
     * @brief get MCTP endpoint ID
     *
     * @return uint8_t - MCTP endpoint ID
     */
    inline uint8_t getMCTPEID() const
    {
        return mctp_eid;
    }

    /**
     * @brief get PLDM type
     *
     * @return pldm type
     */
    inline std::string getPLDMType()
    {
        return pldmType;
    }

    /**
     * @brief get command name
     *
     * @return  the command name
     */
    inline std::string getCommandName()
    {
        return commandName;
    }

  private:
    const std::string pldmType;
    const std::string commandName;
    uint8_t mctp_eid;
    bool pldmVerbose;

  protected:
    uint8_t instanceId;
    pldm::InstanceIdDb instanceIdDb;
    uint8_t numRetries = 0;
};

} // namespace helper
} // namespace pldmtool
