// Choosing the one reader a local file needs, from its declared structure
// alone. Internal. Defined with the draft readers in study_file.cpp, whose
// root check it shares.
#ifndef GAMUT_EXCHANGE_IDENTIFY_HPP
#define GAMUT_EXCHANGE_IDENTIFY_HPP

#include <string>

namespace gamut_core {
namespace exchange {

// A gamut/1 data or model file; a gamut-draft/2 study (a prediction
// included), field model or model contract.
enum class ReaderKind { LegacyData, LegacyModel, Study, FieldModel, Contract };

// Caller holds the HDF5 lock inside a notice scope. Reads the root once,
// leaving dataset contents and nested groups to the selected reader.
ReaderKind identify(const std::string& path);

}  // namespace exchange
}  // namespace gamut_core

#endif  // GAMUT_EXCHANGE_IDENTIFY_HPP
