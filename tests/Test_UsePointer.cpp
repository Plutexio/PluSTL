#include "TestFramework.h"

#include "PluSTL/Pointers/Casts.h"
#include "PluSTL/Pointers/TOwningPointer.h"
#include "PluSTL/Pointers/TUsePointer.h"

PLU_TEST(UsePointer_EqualityIsObjectIdentity)
{
    Plu::TOwningPointer<int> first = Plu::CreateOwning<int>(1);
    Plu::TOwningPointer<int> second = Plu::CreateOwning<int>(1);
    Plu::TUsePointer<int> firstUse = first;
    Plu::TUsePointer<int> firstUseCopy = firstUse;
    Plu::TUsePointer<int> secondUse = second;

    PLU_CHECK(firstUse == firstUseCopy);
    PLU_CHECK_FALSE(firstUse != firstUseCopy);
    PLU_CHECK(firstUse != secondUse);
    PLU_CHECK(Plu::TUsePointer<int>{} == Plu::TUsePointer<int>{nullptr});
    PLU_CHECK(firstUse != Plu::TUsePointer<int>{});
}

PLU_TEST(UsePointer_ExpiredPointersCompareWithoutThrowing)
{
    Plu::TOwningPointer<int> first = Plu::CreateOwning<int>(1);
    Plu::TOwningPointer<int> second = Plu::CreateOwning<int>(2);
    Plu::TUsePointer<int> firstUse = first;
    Plu::TUsePointer<int> firstUseCopy = firstUse;
    Plu::TUsePointer<int> secondUse = second;

    first = nullptr;

    PLU_CHECK(firstUse == firstUseCopy);
    PLU_CHECK(firstUse != secondUse);
    PLU_CHECK(firstUse != Plu::TUsePointer<int>{});
}

PLU_TEST(UsePointer_NullComparisonFollowsIsValid)
{
    Plu::TOwningPointer<int> owner = Plu::CreateOwning<int>(1);
    Plu::TUsePointer<int> use = owner;
    Plu::TUsePointer<int> empty;

    PLU_CHECK(use != nullptr);
    PLU_CHECK_FALSE(use == nullptr);
    PLU_CHECK(empty == nullptr);
    PLU_CHECK_FALSE(empty != nullptr);

    owner = nullptr;

    PLU_CHECK(use == nullptr);
    PLU_CHECK_FALSE(use != nullptr);
}
