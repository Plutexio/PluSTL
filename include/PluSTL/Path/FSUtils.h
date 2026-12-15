//
// Created by Plutex on 2026-12-15.
//

#pragma once

#include "PluSTL/Path/Path.h"

namespace Plu::FSUtils
{
    template<typename CharT, typename Allocator>
    [[nodiscard]] BasicPath<CharT, Allocator> ResolvePath(const BasicPath<CharT, Allocator>& path,
                                                          const BasicPath<CharT, Allocator>& baseDirectory) noexcept
    {
        const bool pathCarriesItsOwnRoot = path.IsAbsolute() || !path.GetRootName().IsEmpty();
        if (pathCarriesItsOwnRoot) {
            return path.GetNormalized();
        }
        return (baseDirectory / path).GetNormalized();
    }
}
