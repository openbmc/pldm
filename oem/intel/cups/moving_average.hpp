#pragma once

#include <chrono>
#include <cstddef>
#include <deque>
#include <utility>

namespace pldm::oem_intel
{

class MovingAverage
{
  public:
    using Clock = std::chrono::steady_clock;
    using TimePoint = Clock::time_point;

    explicit MovingAverage(std::chrono::seconds window) : window(window) {}

    /** @brief Adds a sample and returns the current windowed average.
     *
     *  @param[in] value - the new sample
     *  @param[in] now - timestamp of the sample (defaults to Clock::now())
     *  @return mean of all samples within the trailing window
     */
    double add(double value, TimePoint now = Clock::now())
    {
        samples.emplace_back(now, value);
        sum += value;

        const TimePoint cutoff = now - window;
        while (!samples.empty() && samples.front().first < cutoff)
        {
            sum -= samples.front().second;
            samples.pop_front();
        }

        return sum / static_cast<double>(samples.size());
    }

  private:
    std::chrono::seconds window;
    double sum = 0.0;
    std::deque<std::pair<TimePoint, double>> samples;
};

} // namespace pldm::oem_intel
