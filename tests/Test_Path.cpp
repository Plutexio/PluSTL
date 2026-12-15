//
// Created by Plutex on 2026-12-15.
//

#include "TestFramework.h"

#include "PluSTL/Path/FSUtils.h"
#include "PluSTL/Path/Path.h"

#include <string>

namespace
{
    std::string Normalized(const char* path)
    {
        return Plu::Path(path).GetNormalized().CStr();
    }

    std::string Resolved(const char* path, const char* baseDirectory)
    {
        return Plu::FSUtils::ResolvePath(Plu::Path(path), Plu::Path(baseDirectory)).CStr();
    }
}

PLU_TEST(Path_GetNormalized_DropsCurrentDirectoryAndRedundantSeparators)
{
    PLU_CHECK_EQ(Normalized("./a//b/./c/"), std::string("a/b/c"));
    PLU_CHECK_EQ(Normalized("/a/./b"), std::string("/a/b"));
    PLU_CHECK_EQ(Normalized("."), std::string("."));
    PLU_CHECK_EQ(Normalized(""), std::string(""));
}

PLU_TEST(Path_GetNormalized_ResolvesParentDirectory)
{
    PLU_CHECK_EQ(Normalized("/a/b/../c"), std::string("/a/c"));
    PLU_CHECK_EQ(Normalized("a/b/../../c"), std::string("c"));
    PLU_CHECK_EQ(Normalized("a/.."), std::string("."));
    PLU_CHECK_EQ(Normalized("/a/b/.."), std::string("/a"));
    PLU_CHECK_EQ(Normalized("/a/.."), std::string("/"));
}

PLU_TEST(Path_GetNormalized_KeepsLeadingParentOnRelativePath)
{
    PLU_CHECK_EQ(Normalized("../a"), std::string("../a"));
    PLU_CHECK_EQ(Normalized("../../a/../b"), std::string("../../b"));
    PLU_CHECK_EQ(Normalized("a/../../b"), std::string("../b"));
}

PLU_TEST(Path_GetNormalized_ClampsParentAtRoot)
{
    PLU_CHECK_EQ(Normalized("/.."), std::string("/"));
    PLU_CHECK_EQ(Normalized("/../../a"), std::string("/a"));
}

PLU_TEST(FSUtils_ResolvePath_JoinsRelativePathToBaseDirectory)
{
    PLU_CHECK_EQ(Resolved("./Red.slang", "/Engine/Shaders"), std::string("/Engine/Shaders/Red.slang"));
    PLU_CHECK_EQ(Resolved("../Common/Lib.slang", "/Engine/Shaders/"), std::string("/Engine/Common/Lib.slang"));
    PLU_CHECK_EQ(Resolved("a/b", "base"), std::string("base/a/b"));
}

PLU_TEST(FSUtils_ResolvePath_IgnoresBaseForAbsolutePath)
{
    PLU_CHECK_EQ(Resolved("/Other/./x.slang", "/Engine/Shaders"), std::string("/Other/x.slang"));
}

PLU_TEST(FSUtils_ResolvePath_WithEmptyBaseOnlyNormalizes)
{
    PLU_CHECK_EQ(Resolved("./a/../b", ""), std::string("b"));
}
