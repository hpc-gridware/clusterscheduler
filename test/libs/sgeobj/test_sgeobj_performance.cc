/*___INFO__MARK_BEGIN_NEW__*/
/***************************************************************************
 *  
 *  Copyright 2024-2026 HPC-Gridware GmbH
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
 * @brief Unit tests for performance in `libs/sgeobj`
 */

#include <vector>
#include <cstdio>
#include <cstdlib>

#include <chrono>

#include <cinttypes>
#include "uti/ocs_parse_number.h"
#include "uti/sge_dstring.h"
#include "uti/sge_unistd.h"
#include "uti/sge_stdlib.h"

#include "sgeobj/tom/ocs_tom_all.h"
#include "sgeobj/tom/ocs_tom_model.h"
#include "sgeobj/sge_job.h"
#include "sgeobj/tom/ocs_tom_JB.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_Raw.h"

#include <sge_log.h>

#include "ocs_test_model.h"
#include "ocs_test_number.h"

/*
 * @todo: make it a C++ program
 *    - make the random array a class, e.g. derived from std::list
 *       - constructor taking the size and initializing the random values
 *       - load and save methods
 *       - it should inherit iterators or extended for syntax from std::list
 *    - c++ way to generate random data
 */

int num_jobs = 10;                  ///< how many jobs the benchmark builds
std::vector<uint32_t> random_array; ///< the ids to look up, in random order, so the measurement is not helped by locality
ocs::tom::ListData *master_job_list = nullptr;   ///< the list under test

/**
 * @brief Read the ids of the benchmark, one decimal number per line
 * @param filename the file written by an earlier run
 * @return false if the file cannot be opened or a line is no number, true otherwise
 */
static bool
load_rand_file(const char *filename) {
   bool ret = true;
   char line[100];
   FILE *fp;

   fp = fopen(filename, "r");
   if (fp == nullptr) {
      fprintf(stderr, "error opening file %s for reading\n", filename);
      ret = false;
   } else {
      random_array.assign(num_jobs, 0);
      for (int i = 0; i < num_jobs; i++) {
         char *str;
         if ((str = fgets(line, sizeof(line), fp)) != nullptr) {
            // strtoul() made a line that is no number 0 (CS-3464)
            if (!ocs::uti::parse_number(line, random_array[i])) {
               fprintf(stderr, "line %d of %s is no number\n", i + 1, filename);
               ret = false;
               break;
            }
         } else {
            fprintf(stderr, "reading line %d of %s failed\n", i + 1, filename);
            break;
         }
      }

      fclose(fp);
   }

   return ret;
}

static bool
create_rand_file(const char *filename) {
   bool ret = true;
   FILE *fp;

   srand(time(0));

   // fill in a sequence of job ids into an array
   random_array.assign(num_jobs, 0);
   for (int i = 0; i < num_jobs; i++) {
      random_array[i] = i + 1;
   }

   // shuffle
   for (int i = 0; i < num_jobs; i++) {
      int other = rand() % num_jobs;
      int tmp = random_array[i];
      random_array[i] = random_array[other];
      random_array[other] = tmp;
   }

   fp = fopen(filename, "w");
   if (fp == nullptr) {
      fprintf(stderr, "error opening file %s for writing\n", filename);
      ret = false;
   } else {
      for (int i = 0; i < num_jobs; i++) {
         fprintf(fp, sge_u32"\n", random_array[i]);
      }
      fclose(fp);
   }

   return ret;
}

static bool
load_or_create_rand_file() {
   DSTRING_STATIC(filename_dstr, 100);
   const char *filename_str;
   SGE_STRUCT_STAT stat_buf{0};

   filename_str = sge_dstring_sprintf(&filename_dstr, "test_performance_rand_%d.txt", num_jobs);

   if (SGE_STAT(filename_str, &stat_buf) == 0) {
      // file exists, read contents
      printf("random file %s exists, reading it\n", filename_str);
      return load_rand_file(filename_str);
   } else {
      // file does not exist, create it
      printf("random file %s does not yet exist, creating it\n", filename_str);
      return create_rand_file(filename_str);
   }
}

/**
 * @brief Create the jobs of the measurement in the job list
 * @return true on success
 */
static bool
create_jobs() {
   bool ret = true;
   typedef struct {
      const char *user;
      const char *group;
      const int uid;
      const int gid;
   } user;
   static user users[] = {
      { "bilbo", "hobbit", 100, 100 },
      { "frodo", "hobbit", 101, 100 },
      { "meriadoc", "hobbit", 102, 100 },
      { "peregrin", "hobbit", 103, 100 },
      { "samweis", "hobbit", 104, 100 },
      { "gollum", "hobbit", 105, 100 },
      { "fredegar", "hobbit", 106, 100 },
      { "durin", "dwarf", 107, 101 },
      { "dain", "dwarf", 108, 101 },
      { "gloin", "dwarf", 109, 101 },
      { "gimli", "dwarf", 110, 101 },
      { "balin", "dwarf", 111, 101 },
      { "dwalin", "dwarf", 112, 101 },
      { "fili", "dwarf", 113, 101 },
      { "kili", "dwarf", 114, 101 },
      { "ugluk", "ork", 115, 102 },
      { "grischnakh", "ork", 116, 102 },
      { "azog", "ork", 117, 102 },
      { "bolg", "ork", 118, 102 }
   };
   const int num_users = 19;

   // the global list stays a raw holder (no static owner); it is created here and read through a handle
   if (master_job_list == nullptr) {
      master_job_list = ocs::tom::ListPtr<ocs::tom::JB>::create("job list").release();
   }
   const ocs::tom::List<ocs::tom::JB> jobs(master_job_list);
   auto time_start = std::chrono::high_resolution_clock::now();
   for (int i = 0; i < num_jobs; i++) {
      const auto ep = jobs.emplace_back<JB_job_number>(i + 1);
      int idx = i % num_users;
      ep.set<JB_owner>(users[idx].user);
      ep.set<JB_group>(users[idx].group);
      ep.set<JB_uid>(users[idx].uid);
      ep.set<JB_gid>(users[idx].gid);
   }
   auto time_end = std::chrono::high_resolution_clock::now();
   auto millisecs = std::chrono::duration_cast<std::chrono::milliseconds>(time_end - time_start);
   printf("adding %d jobs took %.3f s\n", num_jobs, millisecs.count() / 1000.0);

   return ret;
}

/**
 * @brief Find every job by its number in random order and change it
 * @return true if every job was found
 */
static bool
update_jobs() {
   bool ret = true;
   int i;

   const ocs::tom::List<ocs::tom::JB> jobs(master_job_list);
   auto time_start = std::chrono::high_resolution_clock::now();
   for (i = 0; i < num_jobs; i++) {
      uint32_t job_id = random_array[i];
      const auto job = jobs.find_first<JB_job_number>(job_id);
      if (job == nullptr) {
         fprintf(stderr, "didn't find job " sge_u32 " in job list\n", job_id);
         ret = false;
         break;
      } else {
         job.add<JB_version>(1);
         job.set<JB_script_file>("/bin/sleep");
         job.set<JB_jobshare>(i);
         job.set<JB_nppri>(job_id % 100);
         // add some sub objects, e.g. a gdil
      }
   }
   auto time_end = std::chrono::high_resolution_clock::now();
   auto millisecs = std::chrono::duration_cast<std::chrono::milliseconds>(time_end - time_start);
   printf("updating %d jobs took %.3f s\n", num_jobs, millisecs.count() / 1000.0);

   return ret;
}

/**
 * @brief Find every job by its number in random order and remove it, then free the list
 * @return true if every job was found
 */
static bool
delete_jobs() {
   bool ret = true;
   int i;

   const ocs::tom::List<ocs::tom::JB> jobs(master_job_list);
   auto time_start = std::chrono::high_resolution_clock::now();
   for (i = 0; i < num_jobs; i++) {
      uint32_t job_id = random_array[i];
      const auto job = jobs.find_first<JB_job_number>(job_id);
      if (job == nullptr) {
         fprintf(stderr, "didn't find job " sge_u32 " in job list\n", job_id);
         ret = false;
         break;
      } else {
         jobs.erase(job);
      }
   }
   ocs::tom::free_raw_list(master_job_list);

   auto time_end = std::chrono::high_resolution_clock::now();
   auto millisecs = std::chrono::duration_cast<std::chrono::milliseconds>(time_end - time_start);
   printf("deleting %d jobs took %.3f s\n", num_jobs, millisecs.count() / 1000.0);


   return ret;
}

/**
 * @brief Measure creating, updating and deleting jobs
 * @param argc the number of arguments
 * @param argv the arguments; argv[1], if given, is the number of jobs
 * @return EXIT_SUCCESS, or EXIT_FAILURE if a step fails
 */
int main(int argc, const char *argv[]) {
   if (argc > 1) {
      num_jobs = ocs_test_number<int>(argv[1], "argument 1");
   }

   ocs::module_test::install_gcs_model();

   printf("Testing with %d jobs\n", num_jobs);

   if (!load_or_create_rand_file()) {
      return EXIT_FAILURE;
   }

   if (!create_jobs()) {
      return EXIT_FAILURE;
   }

   if (!update_jobs()) {
      return EXIT_FAILURE;
   }

   if (!delete_jobs()) {
      return EXIT_FAILURE;
   }

   return EXIT_SUCCESS;
}
