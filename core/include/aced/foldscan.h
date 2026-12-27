// include/aced/foldscan.h
//
// Fold modes that read the text themselves, without the tokenizer: Python,
// YAML, TOML, INI and Markdown. Internal to core; reach them through
// foldModeFor().
#pragma once

#include "aced/foldmode.h"

namespace aced {

const FoldMode *pythonFoldMode();
const FoldMode *yamlFoldMode();
const FoldMode *tomlFoldMode();
const FoldMode *iniFoldMode();
const FoldMode *markdownFoldMode();

}  // namespace aced
