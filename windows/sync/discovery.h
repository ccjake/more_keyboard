// Finds devices in the local network with DNS-SD (mDNS of Windows).
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace mk::win {

struct FoundDevice {
  std::string id;       // 32 lower case hex digits, not proven
  std::string name;     // for display only, not proven
  std::string address;  // IPv4
  std::uint16_t port = 0;
};

class Discovery {
 public:
  // `found` runs on a system thread, also again for known devices. After
  // stop() has returned it is not called any more. All other functions belong
  // to one thread; only stop() may also be called from `found`.
  explicit Discovery(std::function<void(const FoundDevice&)> found);
  ~Discovery();

  // Announces this device and searches for others. Nothing is sent before.
  bool start(const std::string& id, const std::string& name, std::uint16_t port);
  void stop();     // also withdraws the announcement; callable twice
  void refresh();  // search again, for example after a network change

  // Checks what another device announced. False if it is not usable.
  static bool parse(const std::wstring& id, const std::wstring& name, std::uint32_t ip4HostOrder,
                    std::uint16_t port, FoundDevice& out);

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace mk::win
