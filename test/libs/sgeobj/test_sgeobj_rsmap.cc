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

#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "basis_types.h"
#include "sgeobj/cull/sge_all_listsL.h"
#include "sgeobj/sge_answer.h"
#include "sgeobj/sge_centry.h"
#include "sgeobj/sge_centry_rsmap.h"
#include "sgeobj/sge_grantedres.h"
#include "sgeobj/sge_host.h"

#include "ocs_module_test.h"

/**
 * @brief Return the text of the first answer-list element.
 * @param[in] answer_list answer list to inspect (may be nullptr/empty)
 * @return the first answer's text, or "" if the list is empty or has no text
 */
static const char *
first_answer_text(lList *answer_list) {
   const lListElem *aep = lFirst(answer_list);
   const char *text = (aep != nullptr) ? lGetString(aep, AN_text) : nullptr;
   return (text != nullptr) ? text : "";
}

/**
 * @brief Build a complex_values entry as it looks after centry_list_fill_request().
 * @param[in] type    the complex type, e.g. TYPE_RSMAP
 * @param[in] amount  the configured amount, i.e. what CE_doubleval holds
 * @return a CE_Type element the caller has to free
 */
static lListElem *
make_centry(u_long32 type, double amount) {
   lListElem *centry = lCreateElem(CE_Type);

   lSetString(centry, CE_name, "gpu");
   lSetUlong(centry, CE_valtype, type);
   lSetUlong(centry, CE_consumable, CONSUMABLE_YES);
   lSetDouble(centry, CE_doubleval, amount);

   return centry;
}

/**
 * @brief Render the ids of a centry as a blank separated string, in list order.
 * @param[in]  centry the CE_Type element to read
 * @param[out] buffer receives the ids
 * @param[in]  size   size of buffer
 */
static void
ids_to_string(const lListElem *centry, char *buffer, size_t size) {
   buffer[0] = '\0';

   const lListElem *resl;
   for_each_ep(resl, lGetList(centry, CE_resource_map_list)) {
      if (buffer[0] != '\0') {
         strncat(buffer, " ", size - strlen(buffer) - 1);
      }
      strncat(buffer, lGetString(resl, RESL_value), size - strlen(buffer) - 1);
   }
}

// ---------------------------------------------------------------------------

/**
 * @brief CS-2669: an RSMAP configured with a bare amount gets the ids 0 to amount-1,
 *        bounded by the limit the caller passes in (MAX_RSMAP_IDS in qmaster_params).
 */
static void
test_expand_implicit_ids() {
   char ids[1024];

   // T01: a bare amount creates one id per instance, numbered from 0
   {
      lList *al = nullptr;
      lListElem *centry = make_centry(TYPE_RSMAP, 4);
      bool ok = centry_rsmap_expand_implicit_ids(&al, centry, 512);
      ids_to_string(centry, ids, sizeof(ids));
      CHECK(1, "bare amount 4 expands to ids 0 1 2 3",
            ok && lGetNumberOfElem(lGetList(centry, CE_resource_map_list)) == 4 &&
            strcmp(ids, "0 1 2 3") == 0);
      lFreeElem(&centry);
      lFreeList(&al);
   }

   // T02: every implicit id stands for exactly one instance
   {
      lList *al = nullptr;
      lListElem *centry = make_centry(TYPE_RSMAP, 2);
      centry_rsmap_expand_implicit_ids(&al, centry, 512);
      const lListElem *first = lFirst(lGetList(centry, CE_resource_map_list));
      CHECK(2, "implicit id has amount 1", lGetUlong(first, RESL_amount) == 1);
      lFreeElem(&centry);
      lFreeList(&al);
   }

   // T03: an explicit id list is never touched
   {
      lList *al = nullptr;
      lListElem *centry = make_centry(TYPE_RSMAP, 2);
      lAddSubStr(centry, RESL_value, "gpu0", CE_resource_map_list, RESL_Type);
      bool ok = centry_rsmap_expand_implicit_ids(&al, centry, 512);
      ids_to_string(centry, ids, sizeof(ids));
      CHECK(3, "configured ids are left alone", ok && strcmp(ids, "gpu0") == 0);
      lFreeElem(&centry);
      lFreeList(&al);
   }

   // T04: amount 0 is a host without instances, not an error
   {
      lList *al = nullptr;
      lListElem *centry = make_centry(TYPE_RSMAP, 0);
      bool ok = centry_rsmap_expand_implicit_ids(&al, centry, 512);
      CHECK(4, "amount 0 stays without ids",
            ok && lGetList(centry, CE_resource_map_list) == nullptr);
      lFreeElem(&centry);
      lFreeList(&al);
   }

   // T05: a complex which is no RSMAP is not given ids
   {
      lList *al = nullptr;
      lListElem *centry = make_centry(TYPE_INT, 4);
      bool ok = centry_rsmap_expand_implicit_ids(&al, centry, 512);
      CHECK(5, "non RSMAP is not expanded",
            ok && lGetList(centry, CE_resource_map_list) == nullptr);
      lFreeElem(&centry);
      lFreeList(&al);
   }

   // T06: the limit itself is still accepted
   {
      lList *al = nullptr;
      lListElem *centry = make_centry(TYPE_RSMAP, 512);
      bool ok = centry_rsmap_expand_implicit_ids(&al, centry, 512);
      CHECK(6, "amount equal to the limit is expanded",
            ok && lGetNumberOfElem(lGetList(centry, CE_resource_map_list)) == 512);
      lFreeElem(&centry);
      lFreeList(&al);
   }

   // T07: one above the limit is rejected, and nothing is left half expanded
   {
      lList *al = nullptr;
      lListElem *centry = make_centry(TYPE_RSMAP, 513);
      bool ok = centry_rsmap_expand_implicit_ids(&al, centry, 512);
      const char *msg = first_answer_text(al);
      CHECK(7, "amount above the limit is rejected",
            !ok && lGetList(centry, CE_resource_map_list) == nullptr &&
            lGetNumberOfElem(al) == 1 && strstr(msg, "exceeds the limit") != nullptr);
      lFreeElem(&centry);
      lFreeList(&al);
   }

   // T08: a limit of 0 switches the implicit ids off - a bare amount is an error then,
   //      and it is reported as "needs to define IDs", not as a limit that was exceeded
   {
      lList *al = nullptr;
      lListElem *centry = make_centry(TYPE_RSMAP, 1);
      bool ok = centry_rsmap_expand_implicit_ids(&al, centry, 0);
      const char *msg = first_answer_text(al);
      CHECK(8, "limit 0 rejects a bare amount",
            !ok && lGetList(centry, CE_resource_map_list) == nullptr &&
            lGetNumberOfElem(al) == 1 && strstr(msg, "exceeds the limit") == nullptr);
      lFreeElem(&centry);
      lFreeList(&al);
   }

   // T09: an explicit id list is accepted even when the limit is 0 - the limit only
   //      bounds what the system creates on its own
   {
      lList *al = nullptr;
      lListElem *centry = make_centry(TYPE_RSMAP, 1);
      lAddSubStr(centry, RESL_value, "gpu0", CE_resource_map_list, RESL_Type);
      bool ok = centry_rsmap_expand_implicit_ids(&al, centry, 0);
      CHECK(9, "limit 0 does not affect configured ids", ok);
      lFreeElem(&centry);
      lFreeList(&al);
   }

   // T10: a nullptr element is tolerated
   {
      lList *al = nullptr;
      CHECK(10, "nullptr centry is tolerated",
            centry_rsmap_expand_implicit_ids(&al, nullptr, 512));
      lFreeList(&al);
   }
}

/**
 * @brief Add a complex to a master complex list.
 * @param[in,out] master     the list to add to
 * @param[in]     name       name of the complex
 * @param[in]     type       its type, e.g. TYPE_STR
 * @param[in]     consumable its consumable setting, e.g. CONSUMABLE_NO
 */
static void
add_master_centry(lList *master, const char *name, u_long32 type, u_long32 consumable) {
   lListElem *ep = lAddElemStr(&master, CE_name, name, CE_Type);
   lSetUlong(ep, CE_valtype, type);
   lSetUlong(ep, CE_relop, type == TYPE_STR ? CMPLXEQ_OP : CMPLXLE_OP);
   lSetUlong(ep, CE_consumable, consumable);
   lSetUlong(ep, CE_requestable, REQU_YES);
}

/**
 * @brief Build the complex_values entry gpu=1(gpu0[<name>=<value>,...]) as the flatfile reader
 *        leaves it: the characteristics carry only their name and their value as a string.
 * @param[in] names  names of the characteristics
 * @param[in] values their values, one per name
 * @param[in] count  how many characteristics
 * @return a CE_Type element the caller has to free
 */
static lListElem *
make_map_with_characteristics(const char *const names[], const char *const values[], int count) {
   lListElem *centry = make_centry(TYPE_RSMAP, 1);
   lListElem *resl = lAddSubStr(centry, RESL_value, "gpu0", CE_resource_map_list, RESL_Type);
   lSetUlong(resl, RESL_amount, 1);
   for (int i = 0; i < count; i++) {
      lListElem *prop = lCreateElem(CE_Type);
      lSetString(prop, CE_name, names[i]);
      lSetString(prop, CE_stringval, values[i]);
      lAppendElem(lGetOrCreateList(resl, RESL_properties, "properties", CE_Type), prop);
   }
   return centry;
}

/**
 * @brief The characteristics of a resource map instance are checked against the complexes they
 *        name; CS-2714: a complex of type RSMAP is refused.
 */
static void
test_check_characteristics() {
   lList *master = lCreateList("complexes", CE_Type);
   add_master_centry(master, "gpu",       TYPE_RSMAP, CONSUMABLE_YES);
   add_master_centry(master, "nested",    TYPE_RSMAP, CONSUMABLE_YES);
   add_master_centry(master, "gpu_model", TYPE_STR,   CONSUMABLE_NO);
   add_master_centry(master, "gpu_mem",   TYPE_MEM,   CONSUMABLE_YES);

   // T11: a string characteristic is accepted and gets the type of its complex
   {
      const char *names[] = {"gpu_model"};
      const char *values[] = {"A100"};
      lList *al = nullptr;
      lListElem *centry = make_map_with_characteristics(names, values, 1);
      bool ok = centry_check_rsmap_characteristics(&al, centry, master);
      const lListElem *resl = lFirst(lGetList(centry, CE_resource_map_list));
      const lListElem *prop = lFirst(lGetList(resl, RESL_properties));
      CHECK(11, "a string characteristic is accepted and typed",
            ok && lGetUlong(prop, CE_valtype) == TYPE_STR);
      lFreeElem(&centry);
      lFreeList(&al);
   }

   // T12: a consumable complex is accepted - it is never booked, but it is no error either
   {
      const char *names[] = {"gpu_mem"};
      const char *values[] = {"80G"};
      lList *al = nullptr;
      lListElem *centry = make_map_with_characteristics(names, values, 1);
      bool ok = centry_check_rsmap_characteristics(&al, centry, master);
      CHECK(12, "a consumable characteristic is accepted", ok);
      lFreeElem(&centry);
      lFreeList(&al);
   }

   // T13: a resource map is refused, whatever the value, and the message says why
   {
      const char *names[] = {"nested"};
      const char *values[] = {"4"};
      lList *al = nullptr;
      lListElem *centry = make_map_with_characteristics(names, values, 1);
      bool ok = centry_check_rsmap_characteristics(&al, centry, master);
      CHECK(13, "a resource map as characteristic is refused",
            !ok && strstr(first_answer_text(al), "is a resource map") != nullptr);
      lFreeElem(&centry);
      lFreeList(&al);
   }

   // T14: the map itself is no characteristic of its own instances either
   {
      const char *names[] = {"gpu"};
      const char *values[] = {"1"};
      lList *al = nullptr;
      lListElem *centry = make_map_with_characteristics(names, values, 1);
      bool ok = centry_check_rsmap_characteristics(&al, centry, master);
      CHECK(14, "the resource map itself as characteristic is refused", !ok);
      lFreeElem(&centry);
      lFreeList(&al);
   }

   // T15: a name which is no complex is refused
   {
      const char *names[] = {"no_such_complex"};
      const char *values[] = {"x"};
      lList *al = nullptr;
      lListElem *centry = make_map_with_characteristics(names, values, 1);
      bool ok = centry_check_rsmap_characteristics(&al, centry, master);
      CHECK(15, "an unknown characteristic is refused",
            !ok && strstr(first_answer_text(al), "is not a defined complex") != nullptr);
      lFreeElem(&centry);
      lFreeList(&al);
   }

   // T16: a characteristic given twice on one id is refused
   {
      const char *names[] = {"gpu_model", "gpu_model"};
      const char *values[] = {"A100", "H100"};
      lList *al = nullptr;
      lListElem *centry = make_map_with_characteristics(names, values, 2);
      bool ok = centry_check_rsmap_characteristics(&al, centry, master);
      CHECK(16, "a duplicate characteristic is refused",
            !ok && strstr(first_answer_text(al), "is set more than once") != nullptr);
      lFreeElem(&centry);
      lFreeList(&al);
   }

   lFreeList(&master);
}

/**
 * @brief Add a granted RSMAP id to a granted resources list, as the scheduler books it.
 * @param[in,out] gru_list the GRU_Type list to add to
 * @param[in]     name     the name of the resource map
 * @param[in]     host     the host the id is granted on, or "global"
 * @param[in]     id       the granted id
 * @param[in]     devices  the "devices" characteristic of the id, nullptr for none
 */
static void
add_granted_id(lList *gru_list, const char *name, const char *host, const char *id,
               const char *devices) {
   lListElem *gru = nullptr;
   lListElem *ep;
   for_each_rw (ep, gru_list) {
      if (strcmp(lGetString(ep, GRU_name), name) == 0 &&
          strcmp(lGetHost(ep, GRU_host), host) == 0) {
         gru = ep;
         break;
      }
   }
   if (gru == nullptr) {
      gru = lAddElemStr(&gru_list, GRU_name, name, GRU_Type);
      lSetUlong(gru, GRU_type, GRU_RESOURCE_MAP_TYPE);
      lSetHost(gru, GRU_host, host);
   }
   lListElem *resl = lAddSubStr(gru, RESL_value, id, GRU_resource_map_list, RESL_Type);
   lSetUlong(resl, RESL_amount, 1);
   if (devices != nullptr) {
      lListElem *prop = lAddSubStr(resl, CE_name, LOAD_ATTR_DEVICES, RESL_properties, CE_Type);
      lSetString(prop, CE_stringval, devices);
   }
}

/**
 * @brief The access modes of the devices of the granted RSMAP ids are merged to the widest per
 *        path, as sge_execd writes them to devices_allow (CS-3398).
 */
static void
test_device_merge() {
   // T17: two modes of one device are merged to the widest; no mode means read access
   CHECK(17, "access modes are merged to the widest",
         gru_merge_device_mode("", "") == "" && gru_merge_device_mode("", "w") == "rw" &&
         gru_merge_device_mode("r", "w") == "rw" && gru_merge_device_mode("w", "w") == "w" &&
         gru_merge_device_mode("rw", "r") == "rw" && gru_merge_device_mode("r", "") == "r");

   // T18: the format of sge_execd's devices_allow line: ';' separated, a device without a mode
   // stays without one, empty entries are skipped
   {
      lList *grus = lCreateList("granted", GRU_Type);
      add_granted_id(grus, "gpu", "hostA", "gpu0", ";/dev/nvidiactl;;/dev/nvidia0:rw;");
      std::map<std::string, std::string> device_modes;
      gru_list_add_devices(device_modes, grus);
      CHECK(18, "the devices_allow format keeps a device without a mode",
            gru_devices_to_string(device_modes, ';', false) == "/dev/nvidia0:rw;/dev/nvidiactl");
      lFreeList(&grus);
   }

   // T19: a device the filter refuses is left out, and the filter gets the map name and the id
   {
      lList *grus = lCreateList("granted", GRU_Type);
      add_granted_id(grus, "gpu", "hostA", "gpu0", "/dev/nvidia0:rw;bad device:r");
      std::map<std::string, std::string> device_modes;
      std::string refused;
      auto accept = [&refused](const std::string &path, const char *rsmap_name, const char *id) {
         if (path == "bad device") {
            refused = std::string(rsmap_name) + "/" + id;
            return false;
         }
         return true;
      };
      gru_list_add_devices(device_modes, grus, accept);
      CHECK(19, "a refused device is left out",
            gru_devices_to_string(device_modes, ' ', true) == "/dev/nvidia0:rw" &&
            refused == "gpu/gpu0");
      lFreeList(&grus);
   }
}

/**
 * @brief The devices of the granted RSMAP ids, merged per host, as qstat -j shows them (CS-2712).
 */
static void
test_granted_devices() {
   // T20: the devices of all ids on a host are merged, sorted by path, every one with its mode
   {
      lList *grus = lCreateList("granted", GRU_Type);
      add_granted_id(grus, "gpu", "hostA", "gpu0", "/dev/nvidia0:rw;/dev/nvidiactl");
      add_granted_id(grus, "gpu", "hostA", "gpu1", "/dev/nvidiactl:r;/dev/nvidia1:rw");
      const std::string devices = gru_list_get_devices_string(grus, {"hostA"});
      CHECK(20, "the devices of one host are merged and sorted",
            devices == "hostA=(/dev/nvidia0:rw /dev/nvidia1:rw /dev/nvidiactl:r)");
      lFreeList(&grus);
   }

   // T21: each host shows only its own devices, in the order of the hosts; a host without
   // devices is left out
   {
      lList *grus = lCreateList("granted", GRU_Type);
      add_granted_id(grus, "gpu", "hostB", "gpu0", "/dev/nvidia0:rw");
      add_granted_id(grus, "gpu", "hostA", "gpu3", "/dev/nvidia3:w");
      add_granted_id(grus, "nic", "hostA", "nic0", nullptr);
      add_granted_id(grus, "nic", "hostC", "nic0", nullptr);
      const std::string devices = gru_list_get_devices_string(grus, {"hostA", "hostB", "hostC"});
      CHECK(21, "every host shows its own devices",
            devices == "hostA=(/dev/nvidia3:w),hostB=(/dev/nvidia0:rw)");
      lFreeList(&grus);
   }

   // T22: a global grant applies on every host, unless the host has a grant of its own
   {
      lList *grus = lCreateList("granted", GRU_Type);
      add_granted_id(grus, "lic", "global", "l0", "/dev/lic0:r");
      add_granted_id(grus, "lic", "hostB", "l1", "/dev/lic1:r");
      const std::string devices = gru_list_get_devices_string(grus, {"hostA", "hostB"});
      CHECK(22, "a global grant applies on hosts without an own grant",
            devices == "hostA=(/dev/lic0:r),hostB=(/dev/lic1:r)");
      lFreeList(&grus);
   }

   // T23: no devices, no granted resources, no hosts: an empty string
   {
      lList *grus = lCreateList("granted", GRU_Type);
      add_granted_id(grus, "gpu", "hostA", "gpu0", nullptr);
      CHECK(23, "no devices give an empty string",
            gru_list_get_devices_string(grus, {"hostA"}).empty() &&
            gru_list_get_devices_string(nullptr, {"hostA"}).empty() &&
            gru_list_get_devices_string(grus, {}).empty());
      lFreeList(&grus);
   }
}

// ---------------------------------------------------------------------------

/**
 * @brief Module-test entry point; runs the scenarios through the shared frame.
 * @param argc argument count, see ocs_module_test.h for the frame's options
 * @param argv argument vector
 * @return 0 if all checks pass, 1 otherwise, 2 on a usage error
 */
int main(int argc, char *argv[]) {
   lInit(nmv);

   return ocs::module_test::run(argc, argv, {
      {"RSMAP-01", "implicit ids of a resource map with a bare amount (CS-2669)",
       "an RSMAP configured with a bare amount gets the ids 0 to amount-1, bounded by the limit "
       "the caller passes in; configured ids, amount 0 and other types are left alone",
       {"expand a bare amount 4",
        "expand a map with configured ids, one with amount 0 and a non-RSMAP complex",
        "expand an amount equal to the limit and one above it",
        "expand with the limit 0, with and without configured ids",
        "expand nullptr"},
       "the bare amount becomes ids 0 to 3 of amount 1 each, everything else is unchanged, an "
       "amount above the limit and any bare amount under limit 0 are rejected, nullptr is tolerated",
       {}, {1, 2, 3, 4, 5, 6, 7, 8, 9, 10}, test_expand_implicit_ids},
      {"RSMAP-02", "characteristics of a resource map instance (CS-2714)",
       "the characteristics of a resource map instance are checked against the complexes they "
       "name, and a complex of type RSMAP is refused as characteristic",
       {"check a string and a consumable characteristic",
        "check a resource map as characteristic, and the map itself",
        "check an unknown and a duplicate characteristic"},
       "the string and the consumable characteristic are accepted, the string one typed; every "
       "other case is refused with its own message",
       {}, {11, 12, 13, 14, 15, 16}, test_check_characteristics},
      {"RSMAP-03", "merge of the device access modes of granted resource map ids (CS-3398)",
       "the devices of the RSMAP ids granted on a host are merged to the widest access mode per "
       "path, a device without a mode grants read access; sge_execd writes them to devices_allow",
       {"merge access modes",
        "write the devices_allow format",
        "filter a device"},
       "the modes are merged to the widest, a device without a mode and one with w give rw, the "
       "devices_allow format keeps a device without a mode, a refused device is left out",
       {}, {17, 18, 19}, test_device_merge},
      {"RSMAP-04", "devices of the granted resource map ids in qstat -j (CS-2712)",
       "the devices of the RSMAP ids granted to a job are shown per host as "
       "host=(path:mode ...), as qstat -j shows them",
       {"show the devices of one host",
        "show the devices of several hosts, with a global grant",
        "show a job without devices"},
       "every host shows only the devices that apply on it, sorted by path and each with its "
       "mode; no devices give an empty string",
       {}, {20, 21, 22, 23}, test_granted_devices},
   });
}
