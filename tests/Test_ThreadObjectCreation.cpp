//
// Created by Plutex on 2026-11-29.
//
// Thread ownership of control blocks, and handing objects built on a worker over to another
// thread. A wrong-thread use is checked by asking IsOwnedByCurrentThread, so no assert has to
// fire in-process. In a build without the checks every pointer is owned everywhere.

#include "TestFramework.h"

#include "PluSTL/Concurrent/ConcurrentQueue.h"
#include "PluSTL/Pointers/Casts.h"
#include "PluSTL/Pointers/TOwningPointer.h"
#include "PluSTL/Pointers/ThreadObjectCreation.h"
#include "PluSTL/Pointers/TUsePointer.h"
#include "PluSTL/Queue/Queue.h"

#include <atomic>
#include <stdexcept>
#include <thread>
#include <vector>

static_assert(sizeof(void*) != 8 || sizeof(Plu::ControlBlockBase) == 40);

namespace
{
    constexpr bool kChecks = PLU_PTR_THREAD_CHECKS != 0;

    int LiveTokens() { return Plu::ThreadOwnerToken::sLiveCounted.load(); }

    // Runs `body` on a worker, with the calling thread as the target, and waits for it.
    template<typename Body>
    void RunWorker(Body&& body)
    {
        const Plu::ThreadObjectCreationContext context(std::this_thread::get_id());
        std::thread([&] { body(context); }).join();
    }

    struct Outer
    {
        Plu::TOwningPointer<int> Inner = Plu::CreateOwning<int>(1);
    };

    struct Base
    {
        virtual ~Base() = default;
    };

    struct Derived : Base
    {
        int Value = 5;
    };

    struct CountedDerived : Derived
    {
        explicit CountedDerived(std::atomic<int>& counter) : Counter(counter) {}
        ~CountedDerived() override { ++Counter; }
        std::atomic<int>& Counter;
    };

    // A chain through a pointer of another type, so taking the rest of it is a converting move.
    struct Chained : Base
    {
        Plu::TOwningPointer<Derived> Next = Plu::CreateOwning<Derived>();
    };

    struct CountsDestruction
    {
        explicit CountsDestruction(std::atomic<int>& counter) : Counter(counter) {}
        ~CountsDestruction() { ++Counter; }
        std::atomic<int>& Counter;
    };
}

PLU_TEST(ThreadOwnership_PlainObjectBelongsToItsCreator)
{
    auto p = Plu::CreateOwning<int>(5);
    PLU_CHECK(p.IsOwnedByCurrentThread());
    bool other = true;
    std::thread([&] { other = p.IsOwnedByCurrentThread(); }).join();
    PLU_CHECK_EQ(other, !kChecks);
}

PLU_TEST(ThreadOwnership_NullPointerIsOwnedAnywhere)
{
    PLU_CHECK(Plu::TOwningPointer<int>().IsOwnedByCurrentThread());
    bool other = false;
    std::thread([&] { other = Plu::TOwningPointer<int>().IsOwnedByCurrentThread(); }).join();
    PLU_CHECK(other);
}

PLU_TEST(ThreadOwnership_PlainObjectsTakeNoCountedToken)
{
    const int before = Plu::ThreadOwnerToken::sLiveCounted.load();
    for (int i = 0; i < 100; ++i)
    {
        auto p = Plu::CreateOwning<int>(i);
        PLU_CHECK_EQ(Plu::ThreadOwnerToken::sLiveCounted.load(), before);
    }
}

PLU_TEST(ThreadCreation_WorkerOwnsUntilTheLockEnds)
{
    Plu::TOwningPointer<int> object;
    RunWorker([&](const Plu::ThreadObjectCreationContext& context) {
        bool targetOwnsInside = true;
        {
            Plu::ThreadCreationLock lock(context);
            object = Plu::CreateOwningForThread<int>(lock, 7);
            PLU_CHECK(object.IsOwnedByCurrentThread());
            PLU_CHECK_EQ(*object, 7);
            std::thread([&] { targetOwnsInside = object.IsOwnedByCurrentThread(); }).join();
        }
        PLU_CHECK_EQ(targetOwnsInside, !kChecks);
        PLU_CHECK_EQ(object.IsOwnedByCurrentThread(), !kChecks);
    });
    PLU_CHECK(object.IsOwnedByCurrentThread());
    PLU_CHECK_EQ(*object, 7);
}

PLU_TEST(ThreadCreation_NestedObjectsMoveToo)
{
    Plu::TOwningPointer<Outer> created;
    Plu::TOwningPointer<Outer> wrapped;
    RunWorker([&](const Plu::ThreadObjectCreationContext& context) {
        Plu::ThreadCreationLock lock(context);
        created = Plu::CreateOwning<Outer>();
        wrapped = Plu::TOwningPointer<Outer>(new Outer);
        PLU_CHECK(created->Inner.IsOwnedByCurrentThread());
        PLU_CHECK(wrapped->Inner.IsOwnedByCurrentThread());
    });
    PLU_CHECK(created.IsOwnedByCurrentThread());
    PLU_CHECK(created->Inner.IsOwnedByCurrentThread());
    PLU_CHECK(wrapped.IsOwnedByCurrentThread());
    PLU_CHECK(wrapped->Inner.IsOwnedByCurrentThread());
}

PLU_TEST(ThreadCreation_TargetMayCopyAndDestroyAfterJoin)
{
    const int before = LiveTokens();
    {
        Plu::TOwningPointer<Outer> object;
        RunWorker([&](const Plu::ThreadObjectCreationContext& context) {
            Plu::ThreadCreationLock lock(context);
            object = Plu::CreateOwningForThread<Outer>(lock);
        });
        PLU_CHECK_EQ(LiveTokens(), before + (kChecks ? 1 : 0));
        const Plu::TOwningPointer<Outer> copy = object;
        PLU_CHECK_EQ(*copy->Inner, 1);
        PLU_CHECK_EQ(copy.GetOwningCount(), 2);
    }
    PLU_CHECK_EQ(LiveTokens(), before);
}

PLU_TEST(ThreadCreation_ObjectDyingInsideTheLock)
{
    const int before = LiveTokens();
    std::atomic<int> destroyed{0};
    RunWorker([&](const Plu::ThreadObjectCreationContext& context) {
        Plu::ThreadCreationLock lock(context);
        {
            auto object = Plu::CreateOwningForThread<CountsDestruction>(lock, destroyed);
            PLU_CHECK(object.IsOwnedByCurrentThread());
        }
        PLU_CHECK_EQ(destroyed.load(), 1);
    });
    PLU_CHECK_EQ(LiveTokens(), before);
}

PLU_TEST(ThreadCreation_UsePointerOutlivesOwnerAndLock)
{
    const int before = LiveTokens();
    Plu::TOwningPointer<int> object;
    std::atomic<bool> handedOff{false};
    std::atomic<bool> ownerDestroyed{false};
    const Plu::ThreadObjectCreationContext context(std::this_thread::get_id());
    std::thread worker([&] {
        Plu::TUsePointer<int> use;
        {
            Plu::ThreadCreationLock lock(context);
            object = Plu::CreateOwningForThread<int>(lock, 3);
            use = object;
        }
        handedOff.store(true);
        while (!ownerDestroyed.load()) std::this_thread::yield();
        PLU_CHECK_FALSE(use.IsValid());
        PLU_CHECK_EQ(LiveTokens(), before + (kChecks ? 1 : 0));
    });
    while (!handedOff.load()) std::this_thread::yield();
    object = nullptr;
    ownerDestroyed.store(true);
    worker.join();
    PLU_CHECK_EQ(LiveTokens(), before);
}

PLU_TEST(ThreadCreation_EarlyReleaseIsIdempotent)
{
    Plu::TOwningPointer<int> object;
    RunWorker([&](const Plu::ThreadObjectCreationContext& context) {
        int callbacks = 0;
        {
            Plu::ThreadCreationLock lock(context);
            PLU_CHECK(lock.IsCurrent());
            PLU_CHECK_EQ(Plu::ThreadCreationLock::IsAnyOpenOnThisThread(), kChecks);
            lock.OnRelease([&] { ++callbacks; });
            object = Plu::CreateOwningForThread<int>(lock, 1);
            lock.Release();
            PLU_CHECK_EQ(object.IsOwnedByCurrentThread(), !kChecks);
            PLU_CHECK_FALSE(lock.IsCurrent());
            PLU_CHECK_FALSE(Plu::ThreadCreationLock::IsAnyOpenOnThisThread());
            lock.Release();

            const int tokens = LiveTokens();
            auto later = Plu::CreateOwning<int>(2);
            PLU_CHECK(later.IsOwnedByCurrentThread());
            PLU_CHECK_EQ(LiveTokens(), tokens);
        }
        PLU_CHECK_EQ(callbacks, 1);
        PLU_CHECK_FALSE(Plu::ThreadCreationLock::IsAnyOpenOnThisThread());
    });
    PLU_CHECK(object.IsOwnedByCurrentThread());
}

PLU_TEST(ThreadCreation_NestedLocksRestoreTheOuterOne)
{
    Plu::TOwningPointer<int> outerObject;
    Plu::TOwningPointer<int> innerObject;
    Plu::TOwningPointer<int> outerLater;
    RunWorker([&](const Plu::ThreadObjectCreationContext& context) {
        Plu::ThreadCreationLock outer(context);
        outerObject = Plu::CreateOwningForThread<int>(outer, 1);
        {
            Plu::ThreadCreationLock inner(context);
            PLU_CHECK(inner.IsCurrent());
            PLU_CHECK_EQ(outer.IsCurrent(), !kChecks);
            innerObject = Plu::CreateOwningForThread<int>(inner, 2);
        }
        PLU_CHECK(outer.IsCurrent());
        PLU_CHECK_EQ(innerObject.IsOwnedByCurrentThread(), !kChecks);
        PLU_CHECK(outerObject.IsOwnedByCurrentThread());
        outerLater = Plu::CreateOwningForThread<int>(outer, 3);
        PLU_CHECK(outerLater.IsOwnedByCurrentThread());
    });
    PLU_CHECK(outerObject.IsOwnedByCurrentThread());
    PLU_CHECK(innerObject.IsOwnedByCurrentThread());
    PLU_CHECK(outerLater.IsOwnedByCurrentThread());
}

PLU_TEST(ThreadCreation_UnwindingEndsTheLock)
{
    Plu::TOwningPointer<int> object;
    RunWorker([&](const Plu::ThreadObjectCreationContext& context) {
        try
        {
            Plu::ThreadCreationLock lock(context);
            object = Plu::CreateOwningForThread<int>(lock, 1);
            throw std::runtime_error("test");
        }
        catch (const std::runtime_error&) {}
        PLU_CHECK_FALSE(Plu::ThreadCreationLock::IsAnyOpenOnThisThread());
        PLU_CHECK_EQ(object.IsOwnedByCurrentThread(), !kChecks);
    });
    PLU_CHECK(object.IsOwnedByCurrentThread());
}

// The documented shape: the lock first, the pointer after it, so the pointer dies before the lock
// ends. The other way round it would assert on the worker.
PLU_TEST(ThreadCreation_PointerDeclaredAfterTheLockSurvivesAThrow)
{
    const int before = LiveTokens();
    std::atomic<int> destroyed{0};
    RunWorker([&](const Plu::ThreadObjectCreationContext& context) {
        bool caught = false;
        try
        {
            Plu::ThreadCreationLock lock(context);
            auto object = Plu::CreateOwningForThread<CountsDestruction>(lock, destroyed);
            throw std::runtime_error("loading failed");
        }
        catch (const std::runtime_error&) { caught = true; }
        PLU_CHECK(caught);
        PLU_CHECK_EQ(destroyed.load(), 1);
    });
    PLU_CHECK_EQ(LiveTokens(), before);
}

PLU_TEST(ThreadCreation_CallbacksRunInOrderAfterTheFlip)
{
    Plu::TOwningPointer<int> object;
    std::vector<int> order;
    RunWorker([&](const Plu::ThreadObjectCreationContext& context) {
        Plu::ThreadCreationLock lock(context);
        object = Plu::CreateOwningForThread<int>(lock, 1);
        for (int i = 1; i <= 2; ++i)
        {
            lock.OnRelease([&, i] {
                order.push_back(i);
                PLU_CHECK_EQ(object.IsOwnedByCurrentThread(), !kChecks);
                PLU_CHECK_FALSE(Plu::ThreadCreationLock::IsAnyOpenOnThisThread());
            });
        }
        PLU_CHECK(order.empty());
    });
    PLU_CHECK(order == (std::vector<int>{1, 2}));
}

PLU_TEST(ThreadCreation_StressManyWorkersOneContext)
{
    constexpr int kPerWorker = 2000;
    const int before = LiveTokens();
    const unsigned int workers = PluTest::StressThreadCount();
    const Plu::ThreadObjectCreationContext context(std::this_thread::get_id());
    Plu::ConcurrentQueue<Plu::TOwningPointer<Outer>> queue;

    std::vector<std::thread> threads;
    for (unsigned int w = 0; w < workers; ++w)
    {
        threads.emplace_back([&] {
            for (int i = 0; i < kPerWorker; ++i)
            {
                Plu::TOwningPointer<Outer> object;
                {
                    Plu::ThreadCreationLock lock(context);
                    object = Plu::CreateOwningForThread<Outer>(lock);
                }
                queue.PushBack(std::move(object));
            }
        });
    }

    const std::size_t expected = static_cast<std::size_t>(workers) * kPerWorker;
    std::size_t received = 0;
    std::size_t wrong = 0;
    while (received < expected)
    {
        Plu::TOwningPointer<Outer> object;
        if (!queue.TryPopFront(object))
        {
            std::this_thread::yield();
            continue;
        }
        const Plu::TOwningPointer<Outer> copy = object;
        if (!copy.IsOwnedByCurrentThread() || !copy->Inner.IsOwnedByCurrentThread() || *copy->Inner != 1) ++wrong;
        ++received;
    }
    for (std::thread& thread : threads) thread.join();

    PLU_CHECK_EQ(wrong, std::size_t{0});
    PLU_CHECK_EQ(LiveTokens(), before);
}

PLU_TEST(OwningPointer_ConvertingMoveMigratesTheReference)
{
    auto derived = Plu::CreateOwning<Derived>();
    Plu::TOwningPointer<Base> base = std::move(derived);
    PLU_CHECK_EQ(base.GetOwningCount(), 1);
    PLU_CHECK_FALSE(derived);
}

PLU_TEST(OwningPointer_ConvertingMoveAssignReleasesTheOldTarget)
{
    std::atomic<int> destroyed{0};
    Plu::TOwningPointer<Base> base = Plu::CreateOwning<CountedDerived>(destroyed);
    auto derived = Plu::CreateOwning<Derived>();
    base = std::move(derived);
    PLU_CHECK_EQ(destroyed.load(), 1);
    PLU_CHECK_EQ(base.GetOwningCount(), 1);
    PLU_CHECK_FALSE(derived);
}

// Assigning from a pointer that lives inside the object being released.
PLU_TEST(OwningPointer_ConvertingMoveAssignFromInsideTheOldTarget)
{
    Plu::TOwningPointer<Base> base(new Chained);
    base = std::move(static_cast<Chained*>(base.Get())->Next);
    PLU_CHECK_EQ(base.GetOwningCount(), 1);
    PLU_CHECK_EQ(static_cast<Derived*>(base.Get())->Value, 5);
}

PLU_TEST(OwningPointer_ConvertingCopyFromLvalueStillCopies)
{
    auto derived = Plu::CreateOwning<Derived>();
    Plu::TOwningPointer<Base> base = derived;
    PLU_CHECK_EQ(base.GetOwningCount(), 2);
    PLU_CHECK(derived);
    Plu::TOwningPointer<Base> assigned;
    assigned = derived;
    PLU_CHECK_EQ(base.GetOwningCount(), 3);
    PLU_CHECK(derived);
}

PLU_TEST(OwningPointer_ConvertingMoveWorksAfterTheHandoff)
{
    Plu::TOwningPointer<Base> constructed;
    Plu::TOwningPointer<Base> assigned;
    RunWorker([&](const Plu::ThreadObjectCreationContext& context) {
        Plu::TOwningPointer<Derived> first;
        Plu::TOwningPointer<Derived> second;
        {
            Plu::ThreadCreationLock lock(context);
            first = Plu::CreateOwningForThread<Derived>(lock);
            second = Plu::CreateOwningForThread<Derived>(lock);
        }
        Plu::TOwningPointer<Base> base = std::move(first);
        constructed = std::move(base);
        assigned = std::move(second);
        PLU_CHECK_FALSE(first);
        PLU_CHECK_FALSE(second);
    });
    PLU_CHECK(constructed.IsOwnedByCurrentThread());
    PLU_CHECK_EQ(constructed.GetOwningCount(), 1);
    PLU_CHECK(assigned.IsOwnedByCurrentThread());
    PLU_CHECK_EQ(assigned.GetOwningCount(), 1);
}

PLU_TEST(OwningPointer_QueueMovesAfterTheHandoff)
{
    Plu::Queue<Plu::TOwningPointer<Base>> queue;
    Plu::TOwningPointer<Base> popped;
    RunWorker([&](const Plu::ThreadObjectCreationContext& context) {
        for (int i = 0; i < 100; ++i)
        {
            Plu::TOwningPointer<Derived> object;
            {
                Plu::ThreadCreationLock lock(context);
                object = Plu::CreateOwningForThread<Derived>(lock);
            }
            queue.PushBack(std::move(object));
        }
        PLU_CHECK(queue.TryPopFront(popped));
    });
    PLU_CHECK_EQ(queue.Size(), std::size_t{99});
    PLU_CHECK_EQ(popped.GetOwningCount(), 1);
    for (const Plu::TOwningPointer<Base>& object : queue)
    {
        PLU_CHECK(object.IsOwnedByCurrentThread());
        PLU_CHECK_EQ(object.GetOwningCount(), 1);
    }
}
