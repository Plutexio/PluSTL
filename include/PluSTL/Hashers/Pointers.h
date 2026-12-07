#ifndef PLUSTL_POINTERHASHER_H
#define PLUSTL_POINTERHASHER_H

#include <cstddef>
#include "PluSTL/Hashers/Default.h"
#include "PluSTL/Pointers/TUsePointer.h"

namespace Plu
{
    template<typename T>
    struct DefaultHash<TUsePointer<T>>
    {
        std::size_t operator()(const TUsePointer<T>& pointer) const noexcept
        {
            return DefaultHash<const ControlBlockBase*>{}(pointer.control);
        }
    };
}

#endif //PLUSTL_POINTERHASHER_H
