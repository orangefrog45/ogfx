#pragma once

#include <map>
#include <functional>
#include <mutex>
#include <atomic>
#include <vector>

#include "ogfx/events/EventBase.h"
#include "otl/Log.h"

namespace ogfx {
    using TypeId = uint64_t;

    // Listeners may register and deregister while an event is being dispatched, including from its listeners: one
    // registered then hears only later events, one deregistered isn't called again
    class EventManager {
    public:
        static void SetInstance(EventManager* p_instance) {
            mp_instance = p_instance;
        }

        static EventManager& Get() {
            static std::mutex creation_mux;

            {
                std::scoped_lock l{creation_mux};
                if (!mp_instance) mp_instance = new EventManager();
            }

            return *mp_instance;
        }

        template<std::derived_from<Event> EventT>
        static void Dispatch(EventT& _event) {
            auto& self = Get();
            std::scoped_lock l{self.m_mux};

            // Gathered first, as listeners registered from here on aren't called for this event
            std::vector<EventListenerBase<Event>*> listeners;
            auto [first, last] = self.m_listeners.equal_range(EventT::GetId());
            for (auto it = first; it != last; ++it)
                listeners.push_back(&it->second);

            self.m_dispatch_depth++;
            for (auto* p_listener : listeners) {
                // Cleared when deregistered during a dispatch
                if (auto& on_event = reinterpret_cast<EventListenerBase<EventT>*>(p_listener)->OnEvent)
                    on_event(_event);
            }

            if (--self.m_dispatch_depth == 0) {
                for (auto it : self.m_pending_erase)
                    self.m_listeners.erase(it);
                self.m_pending_erase.clear();
            }
        }

        template<typename ListenerT>
        static void Register(ListenerT& listener) {
            if (listener.m_registered) {
                log::Warn("Tried to register an event listener more than once.");
                return;
            }

            uint64_t event_type_id = ListenerT::EventT::GetId();
            listener.m_registered = true;

            std::scoped_lock l{Get().m_mux};
            listener.m_reg = Get().m_listeners.emplace(event_type_id, *reinterpret_cast<EventListenerBase<Event>*>(&listener));
        }

        template<typename ListenerT>
        static void Deregister(ListenerT& listener) {
            if (!listener.m_registered) return;

            listener.m_registered = false;
            auto& self = Get();
            std::scoped_lock l{self.m_mux};

            // A dispatch may hold a pointer to it, so it's erased once the outermost one ends
            if (self.m_dispatch_depth > 0) {
                listener.m_reg->second.OnEvent = nullptr;
                self.m_pending_erase.push_back(listener.m_reg);
            } else {
                self.m_listeners.erase(listener.m_reg);
            }
        }

    private:
        EventManager() = default;

        inline static EventManager* mp_instance = nullptr;

        // Iterators to its elements stay valid as others are added and removed, so listeners can keep theirs
        std::multimap<TypeId, EventListenerBase<Event>> m_listeners{};
        std::vector<std::multimap<TypeId, EventListenerBase<Event>>::iterator> m_pending_erase;
        int m_dispatch_depth = 0;

        // Recursive, so listeners can register, deregister and dispatch from the dispatching thread
        std::recursive_mutex m_mux{};
        std::atomic_uint64_t m_id = 0;
    };
}
