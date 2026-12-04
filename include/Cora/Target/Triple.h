#ifndef CORA_TARGET_TRIPLE_H
#define CORA_TARGET_TRIPLE_H

#include <string>

namespace cora {

    class Triple {
public:
  enum ArchType {
  };

  enum SubArchType {
  };

  enum VendorType {
  };

  enum OSType {
  };

  enum EnvironmentType {
  };

  enum ObjectFormatType {
  };

private:
  std::string Data;

  /// The parsed arch type.
  ArchType Arch{};

  /// The parsed subarchitecture type.
  SubArchType SubArch{};

  /// The parsed vendor type.
  VendorType Vendor{};

  /// The parsed OS type.
  OSType OS{};

  /// The parsed Environment type.
  EnvironmentType Environment{};

  /// The object format type.
  ObjectFormatType ObjectFormat{};

    };

} // namespace cora

#endif // CORA_TARGET_TRIPLE_H
