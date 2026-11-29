//
// Created by Plutex on 2026-11-29.
//

#ifndef PLUSTL_THREADOBJECTCREATION_H
#define PLUSTL_THREADOBJECTCREATION_H

#include <cassert>
#include <cstddef>
#include <thread>
#include <utility>

#include "PluSTL/Functional/MoveOnlyFunction.h"
#include "PluSTL/Pointers/Casts.h"
#include "PluSTL/Pointers/TOwningPointer.h"
#include "PluSTL/Pointers/ThreadOwnerToken.h"
#include "PluSTL/Queue/Queue.h"

namespace Plu
{
    // Building owned objects on a worker and handing them to another thread:
    //
    //     const ThreadObjectCreationContext context(targetThreadId);
    //     ThreadCreationLock lock(context);                  // this thread owns what it creates now
    //     TOwningPointer<Mesh> mesh = CreateOwningForThread<Mesh>(lock);
    //     Load(*mesh);
    //     lock.Release();                                    // ownership passes to the target
    //     queue.PushBack(std::move(mesh));                   // moves are thread-neutral
    //
    // The handoff covers every control block created on the thread while the lock was current:
    // nested objects, and ones made by plain CreateOwning or TOwningPointer(raw). It changes who
    // may use the pointers, nothing more; whatever carries the pointer to the target (a queue's
    // mutex, a join) also has to publish the object's contents.
    //
    // Declare the lock before the pointers it covers, as above: if building throws, they then
    // die while this thread still owns them. Until the lock has ended the target must not reach
    // them, so push to a queue it reads after Release(), or from an OnRelease callback. After it
    // has ended this thread may only move them; one left behind asserts when it is destroyed here.

    // Says which thread gets the objects. Immutable, so workers may share one.
    class ThreadObjectCreationContext
    {
        std::thread::id mTargetThread;

    public:
        explicit ThreadObjectCreationContext(std::thread::id targetThread) : mTargetThread(targetThread)
        {
            assert(targetThread != std::thread::id{} && "ThreadObjectCreationContext needs a target thread");
        }

        [[nodiscard]] std::thread::id GetTargetThread() const { return mTargetThread; }
    };

    // While it is alive, the control blocks the calling thread creates belong to that thread;
    // when it ends (destructor or Release) all of them pass to the context's target thread at
    // once. Locks nest, end in LIFO order and on the thread that started them, and end normally
    // during exception unwinding. Other threads started or used meanwhile (pool tasks,
    // ParallelFor helpers) do not inherit the lock.
    class ThreadCreationLock
    {
        std::thread::id mTargetThread;
        ThreadOwnerToken* mToken = nullptr;      // null when opened without checks and after Release()
        ThreadOwnerToken* mPrevious = nullptr;   // what the thread's slot held before
        bool mReleased = false;
        Queue<MoveOnlyFunction<void()>> mCallbacks;

    public:
        explicit ThreadCreationLock(const ThreadObjectCreationContext& context)
            : mTargetThread(context.GetTargetThread())
        {
#if PLU_PTR_THREAD_CHECKS
            mToken = new ThreadOwnerToken(std::this_thread::get_id(), false);
            ThreadOwnerToken*& slot = CurrentThreadOwnerTokenSlot();
            mPrevious = slot;
            slot = mToken;
#endif
        }

        ThreadCreationLock(const ThreadCreationLock&) = delete;
        ThreadCreationLock& operator=(const ThreadCreationLock&) = delete;

        static void* operator new(std::size_t) = delete;
        static void* operator new[](std::size_t) = delete;

        ~ThreadCreationLock() { Release(); }

        // Ends the lock early. Later calls, and the destructor, do nothing.
        void Release() noexcept
        {
            if (mReleased) return;
            mReleased = true;

            // Decided by what the constructor did, not by this translation unit's macros: one
            // with the checks and one without may share a lock.
            if (mToken != nullptr)
            {
                ThreadOwnerToken*& slot = CurrentThreadOwnerTokenSlot();
                assert(mToken->Owner.load(std::memory_order_relaxed) == std::this_thread::get_id() &&
                    "ThreadCreationLock must end on the thread that started it");
                assert(slot == mToken && "ThreadCreationLocks must end in the reverse order of their creation");
                slot = mPrevious;
                mToken->Owner.store(mTargetThread, std::memory_order_release);
                mToken->Release();
                mToken = nullptr;
            }

            // After the flip, so whatever a callback publishes already belongs to the target.
            while (!mCallbacks.IsEmpty())
            {
                MoveOnlyFunction<void()> callback = std::move(mCallbacks.Front());
                mCallbacks.PopFront();
                callback();
            }
        }

        // Runs `callback` on this thread once the lock has ended, after the objects changed
        // owner, in registration order. It must not throw, and must not use the owning pointers
        // of the handed-off objects other than by moving them.
        void OnRelease(MoveOnlyFunction<void()> callback)
        {
            assert(!mReleased && "ThreadCreationLock::OnRelease called after the lock ended");
            // Without asserts a late callback still runs, rather than being dropped with its owner.
            if (mReleased) callback();
            else mCallbacks.PushBack(std::move(callback));
        }

        // Whether the lock is open and the innermost one on the calling thread. A lock opened
        // without the checks cannot tell the latter, so it is true for as long as it is open.
        [[nodiscard]] bool IsCurrent() const
        {
            return !mReleased && (mToken == nullptr || CurrentThreadOwnerTokenSlot() == mToken);
        }

        // Always false without the checks.
        [[nodiscard]] static bool IsAnyOpenOnThisThread()
        {
#if PLU_PTR_THREAD_CHECKS
            const ThreadOwnerToken* current = CurrentThreadOwnerTokenSlot();
            return current != nullptr && !current->Immortal;
#else
            return false;
#endif
        }
    };

    // CreateOwning for an object meant for the lock's target thread. The open lock is what makes
    // the object change owner, plain CreateOwning inside it gives the same result; this states
    // the intent and asserts that the lock is the one in effect.
    template<typename T, typename... Args>
    TOwningPointer<T> CreateOwningForThread([[maybe_unused]] ThreadCreationLock& lock, Args&&... args)
    {
        assert(lock.IsCurrent() && "CreateOwningForThread needs the calling thread's innermost open lock");
        return CreateOwning<T>(std::forward<Args>(args)...);
    }
}

#endif //PLUSTL_THREADOBJECTCREATION_H
