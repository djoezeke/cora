#ifndef CORA_VET_FMTOPTIONS_H
#define CORA_VET_FMTOPTIONS_H

#include <string>

namespace cora::vet
{

        /// Contains options for cora-vet. 
    /// These options may be read from (cora.toml or coravet.toml) configuration files.
class VetOptions
    {
  static VetOptions getDefaults();

  /// Overwrites all fields in here by the fields of \p Other that have a value.
  /// \p Order specifies precedence of \p Other option.
  VetOptions &mergeWith(const VetOptions &Other, unsigned Order);

  /// Creates a new \c VetOptions instance combined from all fields
  /// of this instance overridden by the fields of \p Other that have a value.
  /// \p Order specifies precedence of \p Other option.
  [[nodiscard]] VetOptions merge(const VetOptions &Other,
                                       unsigned Order) const;

    };

} // namespace cora::vet

#endif // CORA_VET_FMTOPTIONS_H
