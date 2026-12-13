/*___INFO__MARK_BEGIN_NEW__*/
/***************************************************************************
 *
 *  Copyright 2026 HPC-Gridware GmbH
 *
 *  Licensed under the Apache License, Version 2.0 (the "License");
 *  you may not use this file except in compliance with the License.
 *  You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 *  Unless required by applicable law or agreed to in writing, software
 *  distributed under the License is distributed on an "AS IS" BASIS,
 *  WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 *  See the License for the specific language governing permissions and
 *  limitations under the License.
 *
 ***************************************************************************/
/*___INFO__MARK_END_NEW__*/

/** @file
 * @brief Module test of the C allocation functions of uti/ocs_Alloc.h: c_alloc(), c_alloc_uninit(), c_realloc()
 *        and c_free() (CS-3531)
 */

#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <utility>

#include <fcntl.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

#include "uti/ocs_Alloc.h"

#include "ocs_module_test.h"

namespace {

   /** @brief A plain C struct: trivial, what the C allocation functions are for */
   struct plain_t {
      int number;
      double value;
      char *name;
      char buffer[16];
   };

   /**
    * @brief Tell whether every byte of a block is zero
    * @param p start of the block
    * @param size size in bytes
    * @return true if all bytes are 0
    */
   bool
   all_zero(const void *p, const size_t size) {
      const auto *bytes = static_cast<const unsigned char *>(p);
      for (size_t i = 0; i < size; ++i) {
         if (bytes[i] != 0) {
            return false;
         }
      }
      return true;
   }

   /**
    * @brief Allocate and free blocks filled with 0xa5, so that memory that is not zeroed likely shows garbage
    * @param size size of the blocks in bytes
    */
   void
   dirty_heap(const size_t size) {
      for (int i = 0; i < 16; ++i) {
         auto *dirty = static_cast<unsigned char *>(malloc(size));
         memset(dirty, 0xa5, size);
         free(dirty);
      }
   }

   /**
    * @brief Run a function in a child process and tell whether the child was killed by SIGABRT
    *
    * The child's stdout and stderr go to /dev/null, so the stack trace of the abort does not clutter the output,
    * and it writes no core file.
    *
    * @param body the function to run in the child; the child exits with 0 if it returns
    * @return true if the child terminated by SIGABRT
    */
   bool
   aborts_in_child(void (*body)()) {
      const pid_t pid = fork();
      if (pid < 0) {
         perror("fork");
         return false;
      }
      if (pid == 0) {
         const int devnull = open("/dev/null", O_WRONLY);
         if (devnull >= 0) {
            dup2(devnull, STDOUT_FILENO);
            dup2(devnull, STDERR_FILENO);
            close(devnull);
         }
         constexpr struct rlimit no_core{0, 0};
         setrlimit(RLIMIT_CORE, &no_core);
         body();
         _exit(0);
      }
      int status = 0;
      if (waitpid(pid, &status, 0) != pid) {
         return false;
      }
      return WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT;
   }

   // c_free() takes the pointer by reference: a temporary, an expression and a non-pointer select the deleted
   // overload, so these calls do not compile (the build also checks it with the sources in compile_fail/)
   template <typename P>
   concept freeable = requires(P &&p) { ocs::uti::c_free(std::forward<P>(p)); };
   static_assert(freeable<char *&>);
   static_assert(freeable<const char *&>);
   static_assert(freeable<void *&>);
   static_assert(!freeable<char *>);
   static_assert(!freeable<char *&&>);
   static_assert(!freeable<int &>);
   static_assert(!freeable<char *const &>);

   // c_realloc() takes the pointer by reference as well, so it cannot lose the new pointer of a temporary
   template <typename P>
   concept reallocatable = requires(P &&p) { ocs::uti::c_realloc(std::forward<P>(p), 1); };
   static_assert(reallocatable<int *&>);
   static_assert(!reallocatable<int *>);

} // namespace

/**
 * @brief c_alloc() returns zeroed memory, nullptr for 0 elements
 */
static void
test_c_alloc() {
   constexpr size_t n = 100;
   dirty_heap(n * sizeof(plain_t));

   plain_t *many = ocs::uti::c_alloc<plain_t>(n);
   CHECK(1, "c_alloc<plain_t>(100) zeroes all 100 elements", many != nullptr && all_zero(many, n * sizeof(plain_t)));
   ocs::uti::c_free(many);

   CHECK(2, "c_alloc<int>(0) returns nullptr", ocs::uti::c_alloc<int>(0) == nullptr);
}

/**
 * @brief c_alloc_uninit() returns memory that can be written and read completely, nullptr for 0 elements
 */
static void
test_c_alloc_uninit() {
   constexpr size_t n = 1000;
   auto *buffer = ocs::uti::c_alloc_uninit<char>(n);
   CHECK(10, "c_alloc_uninit<char>(1000) returns a block", buffer != nullptr);
   memset(buffer, 'x', n);
   CHECK(11, "all 1000 bytes are writable and keep their value", buffer[0] == 'x' && buffer[n - 1] == 'x');
   ocs::uti::c_free(buffer);

   auto *numbers = ocs::uti::c_alloc_uninit<uint64_t>(n);
   for (size_t i = 0; i < n; ++i) {
      numbers[i] = i * 3;
   }
   CHECK(12, "c_alloc_uninit<uint64_t>(1000) holds 1000 elements", numbers[n - 1] == (n - 1) * 3);
   ocs::uti::c_free(numbers);

   CHECK(13, "c_alloc_uninit<char>(0) returns nullptr", ocs::uti::c_alloc_uninit<char>(0) == nullptr);
}

/**
 * @brief c_realloc() grows and shrinks a block and keeps its content, 0 elements free it
 */
static void
test_c_realloc() {
   int *numbers = nullptr;
   int *result = ocs::uti::c_realloc(numbers, 4);
   CHECK(20, "c_realloc() of nullptr allocates a new block and stores it", numbers != nullptr && result == numbers);
   for (int i = 0; i < 4; ++i) {
      numbers[i] = i + 1;
   }

   ocs::uti::c_realloc(numbers, 100000);
   numbers[99999] = 7;
   CHECK(21, "growing to 100000 elements keeps the first 4 elements",
         numbers[0] == 1 && numbers[1] == 2 && numbers[2] == 3 && numbers[3] == 4 && numbers[99999] == 7);

   ocs::uti::c_realloc(numbers, 2);
   CHECK(22, "shrinking to 2 elements keeps them", numbers[0] == 1 && numbers[1] == 2);

   result = ocs::uti::c_realloc(numbers, 0);
   CHECK(23, "c_realloc() to 0 elements frees the block and sets the pointer to nullptr",
         numbers == nullptr && result == nullptr);
}

/**
 * @brief c_free() releases the memory and sets the pointer to nullptr, for every pointer type
 */
static void
test_c_free() {
   char *text = strdup("text");
   ocs::uti::c_free(text);
   CHECK(30, "c_free() of a char pointer sets it to nullptr", text == nullptr);

   const char *constant = strdup("constant");
   ocs::uti::c_free(constant);
   CHECK(31, "c_free() of a pointer to const sets it to nullptr", constant == nullptr);

   void *untyped = malloc(16);
   ocs::uti::c_free(untyped);
   CHECK(32, "c_free() of a void pointer sets it to nullptr", untyped == nullptr);

   char *null_text = nullptr;
   ocs::uti::c_free(null_text);
   CHECK(33, "c_free() of a nullptr pointer leaves it nullptr", null_text == nullptr);

   char *array[2] = {strdup("a"), strdup("b")};
   ocs::uti::c_free(array[1]);
   CHECK(34, "c_free() of an array element sets that element to nullptr", array[1] == nullptr && array[0] != nullptr);
   ocs::uti::c_free(array[0]);
}

/**
 * @brief A byte size that does not fit into size_t aborts the process instead of allocating less
 */
static void
test_overflow() {
   CHECK(40, "c_alloc() with an overflowing byte size aborts",
         aborts_in_child([] { static_cast<void>(ocs::uti::c_alloc<uint64_t>(SIZE_MAX / 4)); }));
   CHECK(41, "c_alloc_uninit() with an overflowing byte size aborts",
         aborts_in_child([] { static_cast<void>(ocs::uti::c_alloc_uninit<uint64_t>(SIZE_MAX / 4)); }));
   CHECK(42, "c_realloc() with an overflowing byte size aborts", aborts_in_child([] {
            auto *p = ocs::uti::c_alloc_uninit<uint64_t>(1);
            ocs::uti::c_realloc(p, SIZE_MAX / 4);
         }));
   CHECK(43, "the test is not fooled: a child that allocates normally does not abort",
         !aborts_in_child([] {
            auto *p = ocs::uti::c_alloc_uninit<uint64_t>(1);
            ocs::uti::c_free(p);
         }));
}

/**
 * @brief Module-test entry point; runs the scenarios through the shared frame
 * @param argc argument count, see ocs_module_test.h for the frame's options
 * @param argv argument vector
 * @return 0 if all checks pass, 1 otherwise, 2 on a usage error
 */
int main(int argc, char *argv[]) {
   return ocs::module_test::run(argc, argv, {
      {"ALLOC-01", "c_alloc() (CS-3531)",
       "c_alloc() gives zeroed C memory for n elements of a trivial type",
       {"allocate 100 plain structs on a dirtied heap", "allocate 0 elements"},
       "the memory is zero, 0 elements give nullptr",
       {}, {1, 2}, test_c_alloc},
      {"ALLOC-02", "c_alloc_uninit() (CS-3531)",
       "c_alloc_uninit() gives uninitialised C memory for n elements that can be used completely",
       {"allocate 1000 bytes and write them", "allocate 1000 uint64_t and write them", "allocate 0 elements"},
       "every element is writable and keeps its value, 0 elements give nullptr",
       {}, {10, 11, 12, 13}, test_c_alloc_uninit},
      {"ALLOC-03", "c_realloc() (CS-3531)",
       "c_realloc() resizes a block, keeps the content and stores the new pointer; 0 elements free it",
       {"resize nullptr to 4 elements", "grow to 100000 elements", "shrink to 2 elements", "resize to 0"},
       "the kept elements have their values, the pointer is updated, 0 gives nullptr",
       {}, {20, 21, 22, 23}, test_c_realloc},
      {"ALLOC-04", "c_free() (CS-3531)",
       "c_free() releases a block and sets the pointer to nullptr; only a named pointer compiles (compile_fail/)",
       {"free a char, a const char and a void pointer", "free a nullptr pointer", "free an array element"},
       "every freed pointer is nullptr afterwards, nothing crashes",
       {}, {30, 31, 32, 33, 34}, test_c_free},
      {"ALLOC-05", "overflow (CS-3531)",
       "a byte size n * sizeof(T) that does not fit into size_t aborts the process",
       {"call c_alloc(), c_alloc_uninit() and c_realloc() with SIZE_MAX / 4 uint64_t in a child each",
        "allocate normally in a child"},
       "the three children die by SIGABRT, the normal one exits",
       {}, {40, 41, 42, 43}, test_overflow},
   });
}
