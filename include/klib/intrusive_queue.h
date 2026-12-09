// intrusive_queue.h
//
// VesperaOS - operating system for the x86_64 architecture
// 
// Copyright (c) 2025 Linus Genz <mail@linusgenz.dev>
// 
// Created by Linus Genz on 21.11.25.
//
// This file is part of VesperaOS.
// 
// VesperaOS is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
// 
// VesperaOS is distributed in the hope that it will be useful,
// but WITHOUIntrusiveNode ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// GNU General Public License for more details.
// 
// You should have received a copy of the GNU General Public License
// along with VesperaOS. If not, see <https://www.gnu.org/licenses/>.

#ifndef VESPERAOS_INTRUSIVE_QUEUE_H
#define VESPERAOS_INTRUSIVE_QUEUE_H

#include <klib/concepts.h>

template <typename T>
concept IntrusiveNode = requires(T t)
{
    { t.next } -> klib::same_as<T *>;
};

template<typename Node>
class IntrusiveQueue {
    Node *head_ = nullptr;
    Node *tail_ = nullptr;
    usize size_ = 0;

public:
    IntrusiveQueue() : head_(nullptr), tail_(nullptr) {}


    IntrusiveQueue(const IntrusiveQueue &) = delete;

    IntrusiveQueue &operator=(const IntrusiveQueue &) = delete;

    // FIFO
    void push(Node *element) {

        if (!head_) {
            head_ = tail_ = element;
            element->next = nullptr;
        } else {
            tail_->next = element;
            tail_ = element;
            element->next = nullptr;
        }
        __atomic_store_n(&size_, size_ + 1, __ATOMIC_RELAXED);
    }

    // LIFO
    void push_front(Node *element) {
        element->next = head_;
        head_ = element;
        if (!tail_) tail_ = element;
        __atomic_store_n(&size_, size_ + 1, __ATOMIC_RELAXED);
    }

    // FIFO
    Node *pop() {
        if (!head_) return nullptr;

        Node *element = head_;
        head_ = head_->next;
        if (!head_) tail_ = nullptr;
        element->next = nullptr;
        if (size_ > 0) {
            __atomic_store_n(&size_, size_ - 1, __ATOMIC_RELAXED);
        }
        return element;
    }

    // Remove specific element
    bool remove(Node *target) {
        if (!head_) return false;

        if (head_ == target) {
            head_ = head_->next;
            if (!head_) tail_ = nullptr;
            target->next = nullptr;
            if (size_ > 0) {
                __atomic_store_n(&size_, size_ - 1, __ATOMIC_RELAXED);
            }
            return true;
        }

        Node *prev = head_;
        Node *cur = head_->next;
        while (cur) {
            if (cur == target) {
                prev->next = cur->next;
                if (cur == tail_) tail_ = prev;
                cur->next = nullptr;
                if (size_ > 0) {
                    __atomic_store_n(&size_, size_ - 1, __ATOMIC_RELAXED);
                }
                return true;
            }
            prev = cur;
            cur = cur->next;
        }
        return false;
    }

    template<typename Predicate>
    Node *extract_if(Predicate &&pred, Node **out_tail = nullptr) {
        Node *result_head = nullptr;
        Node *result_tail = nullptr;

        Node *prev = nullptr;
        Node *cur = head_;
        usize removed = 0;

        while (cur) {
            Node *next = cur->next;
            if (pred(cur)) {
                // Entferne aus Queue
                if (prev) prev->next = next;
                else head_ = next;

                if (cur == tail_) tail_ = prev;

                cur->next = nullptr;
                if (result_tail) {
                    result_tail->next = cur;
                    result_tail = cur;
                } else {
                    result_head = result_tail = cur;
                }
                ++removed;
            } else {
                prev = cur;
            }
            cur = next;
        }

        if (removed > 0) {
            const usize next_size = (size_ >= removed) ? (size_ - removed) : 0;
            __atomic_store_n(&size_, next_size, __ATOMIC_RELAXED);
        }

        if (out_tail) *out_tail = result_tail;
        return result_head;
    }

    template<typename Predicate>
    Node *pop_first_matching(Predicate &&pred) {
        Node *prev = nullptr;
        Node *cur = head_;
        while (cur) {
            if (pred(cur)) {
                if (prev) prev->next = cur->next;
                else head_ = cur->next;
                if (cur == tail_) tail_ = prev;
                cur->next = nullptr;
                if (size_ > 0) {
                    __atomic_store_n(&size_, size_ - 1, __ATOMIC_RELAXED);
                }
                return cur;
            }
            prev = cur;
            cur = cur->next;
        }
        return nullptr;
    }

    template<typename Predicate>
    void for_each(Predicate&& pred) const {
        Node* cur = head_;
        while (cur) {
            Node* next = cur->next;
            pred(cur);
            cur = next;
        }
    }

    [[nodiscard]] bool contains(const Node *target) const {
        const Node *cur = head_;
        while (cur) {
            if (cur == target) return true;
            cur = cur->next;
        }
        return false;
    }

    [[nodiscard]] bool empty() const {
        return head_ == nullptr;
    }

    [[nodiscard]] usize size() const {
        return __atomic_load_n(&size_, __ATOMIC_RELAXED);
    }

    [[nodiscard]] Node *front() {
        return head_;
    }

    [[nodiscard]] const Node *front() const {
        return __atomic_load_n(&head_, __ATOMIC_RELAXED);
    }

    void clear() {
        head_ = nullptr;
        tail_ = nullptr;
        __atomic_store_n(&size_, 0, __ATOMIC_RELAXED);
    }
};

#endif //VESPERAOS_INTRUSIVE_QUEUE_H
