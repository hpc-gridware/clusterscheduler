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
#include "sgeobj/tom/ocs_tom_all.h"
#include "sgeobj/tom/ocs_tom_model.h"
#include "sgeobj/sge_answer.h"
#include "sgeobj/sge_centry.h"
#include "sgeobj/sge_centry_rsmap.h"
#include "sgeobj/sge_grantedres.h"
#include "sgeobj/ocs_GrantedResources.h"
#include "sgeobj/tom/ocs_tom_GRU.h"
#include "sgeobj/sge_host.h"
#include "tom/ocs_Element.h"
#include "sgeobj/tom/ocs_tom_CE.h"
#include "sgeobj/tom/ocs_tom_EH.h"
#include "sgeobj/tom/ocs_tom_RESL.h"
#include "sgeobj/tom/ocs_tom_RUE.h"
#include "tom/ocs_List.h"
#include "tom/ocs_ElementCore.h"

#include "ocs_module_test.h"
#include "ocs_test_model.h"
#include "ocs_test_cell.h"

/**
 * @brief Return the text of the first answer-list element.
 * @param[in] answer_list answer list to inspect (may be nullptr/empty)
 * @return the first answer's text, or "" if the list is empty or has no text
 */
static const char *
first_answer_text(const ocs::tom::ConstList<ocs::tom::AN> answer_list) {
   const auto aep = answer_list.front();
   const char *text = aep ? aep.get<AN_text>() : nullptr;
   return (text != nullptr) ? text : "";
}

/**
 * @brief Build a complex_values entry as it looks after centry_list_fill_request().
 * @param[in] type    the complex type, e.g. TYPE_RSMAP
 * @param[in] amount  the configured amount, i.e. what CE_doubleval holds
 * @return the CE element
 */
static ocs::tom::ElementPtr<ocs::tom::CE>
make_centry(uint32_t type, double amount) {
   auto centry = ocs::tom::ElementPtr<ocs::tom::CE>::create();

   centry->set<CE_name>("gpu");
   centry->set<CE_valtype>(type);
   centry->set<CE_consumable>(CONSUMABLE_YES);
   centry->set<CE_doubleval>(amount);

   return centry;
}

/**
 * @brief Render the ids of a centry as a blank separated string, in list order.
 * @param[in]  centry the CE element to read
 * @param[out] buffer receives the ids
 * @param[in]  size   size of buffer
 */
static void
ids_to_string(const ocs::tom::ConstElement<ocs::tom::CE> centry, char *buffer, const size_t size) {
   buffer[0] = '\0';

   for (const ocs::tom::ConstElement<ocs::tom::RESL> resl : centry.get<CE_resource_map_list>()) {
      if (buffer[0] != '\0') {
         strncat(buffer, " ", size - strlen(buffer) - 1);
      }
      strncat(buffer, resl.get<RESL_value>(), size - strlen(buffer) - 1);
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
      ocs::tom::ListPtr<ocs::tom::AN> al;
      auto centry = make_centry(static_cast<uint32_t>(ocs::CEntry::Type::RSMAP), 4);
      bool ok = centry_rsmap_expand_implicit_ids(&al, *centry, 512);
      ids_to_string(*centry, ids, sizeof(ids));
      CHECK(1, "bare amount 4 expands to ids 0 1 2 3",
            ok && centry->get<CE_resource_map_list>().size() == 4 &&
            strcmp(ids, "0 1 2 3") == 0);
      centry.reset();
      al.reset();
   }

   // T02: every implicit id stands for exactly one instance
   {
      ocs::tom::ListPtr<ocs::tom::AN> al;
      auto centry = make_centry(static_cast<uint32_t>(ocs::CEntry::Type::RSMAP), 2);
      centry_rsmap_expand_implicit_ids(&al, *centry, 512);
      ocs::tom::ConstElement<ocs::tom::RESL> first = centry->get<CE_resource_map_list>().front();
      CHECK(2, "implicit id has amount 1", first.get<RESL_amount>() == 1);
      centry.reset();
      al.reset();
   }

   // T03: an explicit id list is never touched
   {
      ocs::tom::ListPtr<ocs::tom::AN> al;
      auto centry = make_centry(static_cast<uint32_t>(ocs::CEntry::Type::RSMAP), 2);
      centry->emplace_back_in<CE_resource_map_list, RESL_value>("gpu0");
      bool ok = centry_rsmap_expand_implicit_ids(&al, *centry, 512);
      ids_to_string(*centry, ids, sizeof(ids));
      CHECK(3, "configured ids are left alone", ok && strcmp(ids, "gpu0") == 0);
      centry.reset();
      al.reset();
   }

   // T04: amount 0 is a host without instances, not an error
   {
      ocs::tom::ListPtr<ocs::tom::AN> al;
      auto centry = make_centry(static_cast<uint32_t>(ocs::CEntry::Type::RSMAP), 0);
      bool ok = centry_rsmap_expand_implicit_ids(&al, *centry, 512);
      CHECK(4, "amount 0 stays without ids",
            ok && centry->get<CE_resource_map_list>() == nullptr);
      centry.reset();
      al.reset();
   }

   // T05: a complex which is no RSMAP is not given ids
   {
      ocs::tom::ListPtr<ocs::tom::AN> al;
      auto centry = make_centry(static_cast<uint32_t>(ocs::CEntry::Type::INT), 4);
      bool ok = centry_rsmap_expand_implicit_ids(&al, *centry, 512);
      CHECK(5, "non RSMAP is not expanded",
            ok && centry->get<CE_resource_map_list>() == nullptr);
      centry.reset();
      al.reset();
   }

   // T06: the limit itself is still accepted
   {
      ocs::tom::ListPtr<ocs::tom::AN> al;
      auto centry = make_centry(static_cast<uint32_t>(ocs::CEntry::Type::RSMAP), 512);
      bool ok = centry_rsmap_expand_implicit_ids(&al, *centry, 512);
      CHECK(6, "amount equal to the limit is expanded",
            ok && centry->get<CE_resource_map_list>().size() == 512);
      centry.reset();
      al.reset();
   }

   // T07: one above the limit is rejected, and nothing is left half expanded
   {
      ocs::tom::ListPtr<ocs::tom::AN> al;
      auto centry = make_centry(static_cast<uint32_t>(ocs::CEntry::Type::RSMAP), 513);
      bool ok = centry_rsmap_expand_implicit_ids(&al, *centry, 512);
      const char *msg = first_answer_text(al);
      CHECK(7, "amount above the limit is rejected",
            !ok && centry->get<CE_resource_map_list>() == nullptr &&
            al->size() == 1 && strstr(msg, "exceeds the limit") != nullptr);
      centry.reset();
      al.reset();
   }

   // T08: a limit of 0 switches the implicit ids off - a bare amount is an error then,
   //      and it is reported as "needs to define IDs", not as a limit that was exceeded
   {
      ocs::tom::ListPtr<ocs::tom::AN> al;
      auto centry = make_centry(static_cast<uint32_t>(ocs::CEntry::Type::RSMAP), 1);
      bool ok = centry_rsmap_expand_implicit_ids(&al, *centry, 0);
      const char *msg = first_answer_text(al);
      CHECK(8, "limit 0 rejects a bare amount",
            !ok && centry->get<CE_resource_map_list>() == nullptr &&
            al->size() == 1 && strstr(msg, "exceeds the limit") == nullptr);
      centry.reset();
      al.reset();
   }

   // T09: an explicit id list is accepted even when the limit is 0 - the limit only
   //      bounds what the system creates on its own
   {
      ocs::tom::ListPtr<ocs::tom::AN> al;
      auto centry = make_centry(static_cast<uint32_t>(ocs::CEntry::Type::RSMAP), 1);
      centry->emplace_back_in<CE_resource_map_list, RESL_value>("gpu0");
      bool ok = centry_rsmap_expand_implicit_ids(&al, *centry, 0);
      CHECK(9, "limit 0 does not affect configured ids", ok);
      centry.reset();
      al.reset();
   }

   // T10: a nullptr element is tolerated
   {
      ocs::tom::ListPtr<ocs::tom::AN> al;
      CHECK(10, "nullptr centry is tolerated",
            centry_rsmap_expand_implicit_ids(&al, ocs::tom::Element<ocs::tom::CE>(), 512));
      al.reset();
   }
}

/**
 * @brief Add a complex to a master complex list.
 * @param[in,out] master     the list to add to
 * @param[in]     name       name of the complex
 * @param[in]     type       its type, e.g. ocs::CEntry::Type::STR
 * @param[in]     consumable its consumable setting, e.g. CONSUMABLE_NO
 */
static void
add_master_centry(const ocs::tom::List<ocs::tom::CE> master, const char *name, const ocs::CEntry::Type type,
                  const uint32_t consumable) {
   const auto ep = master.emplace_back<CE_name>(name);
   ep.set<CE_valtype>(static_cast<uint32_t>(type));
   ep.set<CE_relop>(type == ocs::CEntry::Type::STR ? CMPLXEQ_OP : CMPLXLE_OP);
   ep.set<CE_consumable>(consumable);
   ep.set<CE_requestable>(REQU_YES);
}

/**
 * @brief Build the complex_values entry gpu=1(gpu0[<name>=<value>,...]) as the flatfile reader
 *        leaves it: the characteristics carry only their name and their value as a string.
 * @param[in] names  names of the characteristics
 * @param[in] values their values, one per name
 * @param[in] count  how many characteristics
 * @return the CE element
 */
static ocs::tom::ElementPtr<ocs::tom::CE>
make_map_with_characteristics(const char *const names[], const char *const values[], int count) {
   auto centry = make_centry(static_cast<uint32_t>(ocs::CEntry::Type::RSMAP), 1);
   ocs::tom::Element<ocs::tom::RESL> resl = centry->emplace_back_in<CE_resource_map_list, RESL_value>("gpu0");
   resl.set<RESL_amount>(1);
   for (int i = 0; i < count; i++) {
      auto prop = ocs::tom::ElementPtr<ocs::tom::CE>::create();
      prop->set<CE_name>(names[i]);
      prop->set<CE_stringval>(values[i]);
      resl.get_or_create<RESL_properties>("properties").push_back(std::move(prop));
   }
   return centry;
}

/**
 * @brief The characteristics of a resource map instance are checked against the complexes they
 *        name; CS-2714: a complex of type RSMAP is refused.
 */
static void
test_check_characteristics() {
   auto master = ocs::tom::ListPtr<ocs::tom::CE>::create("complexes");
   add_master_centry(*master, "gpu",       ocs::CEntry::Type::RSMAP, CONSUMABLE_YES);
   add_master_centry(*master, "nested",    ocs::CEntry::Type::RSMAP, CONSUMABLE_YES);
   add_master_centry(*master, "gpu_model", ocs::CEntry::Type::STR,   CONSUMABLE_NO);
   add_master_centry(*master, "gpu_mem",   ocs::CEntry::Type::MEM,   CONSUMABLE_YES);

   // T11: a string characteristic is accepted and gets the type of its complex
   {
      const char *names[] = {"gpu_model"};
      const char *values[] = {"A100"};
      ocs::tom::ListPtr<ocs::tom::AN> al;
      auto centry = make_map_with_characteristics(names, values, 1);
      bool ok = centry_check_rsmap_characteristics(&al, *centry, *master);
      ocs::tom::ConstElement<ocs::tom::RESL> resl = centry->get<CE_resource_map_list>().front();
      ocs::tom::ConstElement<ocs::tom::CE> prop = resl.get<RESL_properties>().front();
      CHECK(11, "a string characteristic is accepted and typed",
            ok && static_cast<ocs::CEntry::Type>(prop.get<CE_valtype>()) ==
                  ocs::CEntry::Type::STR);
      centry.reset();
      al.reset();
   }

   // T12: a consumable complex is accepted - it is never booked, but it is no error either
   {
      const char *names[] = {"gpu_mem"};
      const char *values[] = {"80G"};
      ocs::tom::ListPtr<ocs::tom::AN> al;
      auto centry = make_map_with_characteristics(names, values, 1);
      bool ok = centry_check_rsmap_characteristics(&al, *centry, *master);
      CHECK(12, "a consumable characteristic is accepted", ok);
      centry.reset();
      al.reset();
   }

   // T13: a resource map is refused, whatever the value, and the message says why
   {
      const char *names[] = {"nested"};
      const char *values[] = {"4"};
      ocs::tom::ListPtr<ocs::tom::AN> al;
      auto centry = make_map_with_characteristics(names, values, 1);
      bool ok = centry_check_rsmap_characteristics(&al, *centry, *master);
      CHECK(13, "a resource map as characteristic is refused",
            !ok && strstr(first_answer_text(al), "is a resource map") != nullptr);
      centry.reset();
      al.reset();
   }

   // T14: the map itself is no characteristic of its own instances either
   {
      const char *names[] = {"gpu"};
      const char *values[] = {"1"};
      ocs::tom::ListPtr<ocs::tom::AN> al;
      auto centry = make_map_with_characteristics(names, values, 1);
      bool ok = centry_check_rsmap_characteristics(&al, *centry, *master);
      CHECK(14, "the resource map itself as characteristic is refused", !ok);
      centry.reset();
      al.reset();
   }

   // T15: a name which is no complex is refused
   {
      const char *names[] = {"no_such_complex"};
      const char *values[] = {"x"};
      ocs::tom::ListPtr<ocs::tom::AN> al;
      auto centry = make_map_with_characteristics(names, values, 1);
      bool ok = centry_check_rsmap_characteristics(&al, *centry, *master);
      CHECK(15, "an unknown characteristic is refused",
            !ok && strstr(first_answer_text(al), "is not a defined complex") != nullptr);
      centry.reset();
      al.reset();
   }

   // T16: a characteristic given twice on one id is refused; a debug build refuses the duplicate already at the
   // append (N-H-18), so the checks are suspended while the input is built
   {
      const ocs::tom::UniqueCheckSuspension suspension;
      const char *names[] = {"gpu_model", "gpu_model"};
      const char *values[] = {"A100", "H100"};
      ocs::tom::ListPtr<ocs::tom::AN> al;
      auto centry = make_map_with_characteristics(names, values, 2);
      bool ok = centry_check_rsmap_characteristics(&al, *centry, *master);
      CHECK(16, "a duplicate characteristic is refused",
            !ok && strstr(first_answer_text(al), "is set more than once") != nullptr);
      centry.reset();
      al.reset();
   }

}

// ---------------------------------------------------------------------------

/**
 * @brief A resource map instance with its amount
 * @param id the instance id
 * @param amount its amount
 * @return the RESL element
 */
static ocs::tom::ElementPtr<ocs::tom::RESL>
make_resl(const char *id, const uint32_t amount) {
   auto resl = ocs::tom::ElementPtr<ocs::tom::RESL>::create();
   resl->set<RESL_value>(id);
   resl->set<RESL_amount>(amount);
   return resl;
}

/**
 * @brief CS-3124: host_debit_rsmap() in the check mode reports an over-booked id and leaves the host alone
 *
 * The host configures the resource map "gpu" with the id gpu0 of amount 1; gpu0 is utilized with 1.
 */
static void
test_debit_check_mode() {
   auto host = ocs::tom::ElementPtr<ocs::tom::EH>::create();

   auto config = ocs::tom::ElementPtr<ocs::tom::CE>::create();
   config->set<CE_name>("gpu");
   auto configured = ocs::tom::ListPtr<ocs::tom::RESL>::create("");
   configured->push_back(make_resl("gpu0", 1));
   configured->push_back(make_resl("gpu1", 1));
   config->set<CE_resource_map_list>(std::move(configured));
   auto configs = ocs::tom::ListPtr<ocs::tom::CE>::create("");
   configs->push_back(std::move(config));
   host->set<EH_consumable_config_list>(std::move(configs));

   auto utilization = ocs::tom::ElementPtr<ocs::tom::RUE>::create();
   utilization->set<RUE_name>("gpu");
   auto utilized = ocs::tom::ListPtr<ocs::tom::RESL>::create("");
   utilized->push_back(make_resl("gpu0", 1));
   utilization->set<RUE_utilized_now_resource_map_list>(std::move(utilized));
   auto utilizations = ocs::tom::ListPtr<ocs::tom::RUE>::create("");
   utilizations->push_back(std::move(utilization));
   host->set<EH_resource_utilization>(std::move(utilizations));

   const auto utilized_list = [&host]() {
      return host->get<EH_resource_utilization>().front().get<RUE_utilized_now_resource_map_list>();
   };

   // T17: the used id does not fit a second time
   {
      bool fits = true;
      const auto request = make_resl("gpu0", 1);
      host_debit_rsmap(*host, "gpu", *request, 1, &fits);
      CHECK(17, "an id already in use does not fit again", !fits);
   }

   // T18/T19: the free id fits, and checking it does not add a utilization entry to the host
   {
      bool fits = true;
      const auto request = make_resl("gpu1", 1);
      const size_t entries_before = utilized_list().size();
      host_debit_rsmap(*host, "gpu", *request, 1, &fits);
      CHECK(18, "a free id fits", fits);
      CHECK(19, "the check leaves the utilization of the host unchanged",
            utilized_list().size() == entries_before);
   }

   // T20: more than configured does not fit
   {
      bool fits = true;
      const auto request = make_resl("gpu1", 2);
      host_debit_rsmap(*host, "gpu", *request, 1, &fits);
      CHECK(20, "an amount above the configured one does not fit", !fits);
   }

   // T21: an id the host does not configure is not judged, as before
   {
      bool fits = true;
      const auto request = make_resl("gpu9", 1);
      host_debit_rsmap(*host, "gpu", *request, 1, &fits);
      CHECK(21, "an id the host does not configure is not judged", fits);
   }

   // T22: a resource without a utilization entry on the host is not judged and counts no modification
   {
      bool fits = true;
      const auto request = make_resl("gpu0", 1);
      const int mods = host_debit_rsmap(*host, "fpga", *request, 1, &fits);
      CHECK(22, "a resource the host does not utilize is not judged", fits && mods == 0);
   }

   // T23: an id of amount 2 with 1 in use still takes 1
   {
      const auto configured_list = host->get<EH_consumable_config_list>().front().get<CE_resource_map_list>();
      configured_list.push_back(make_resl("gpu2", 2));
      utilized_list().push_back(make_resl("gpu2", 1));
      bool fits = true;
      const auto request = make_resl("gpu2", 1);
      host_debit_rsmap(*host, "gpu", *request, 1, &fits);
      CHECK(23, "an id of amount 2 with 1 in use takes 1 more", fits);
   }
}


/**
 * @brief Add a granted RSMAP id to a granted resources list, as the scheduler books it.
 * @param[in] gru_list the GRU list to add to
 * @param[in] name     the name of the resource map
 * @param[in] host     the host the id is granted on, or "global"
 * @param[in] id       the granted id
 * @param[in] devices  the "devices" characteristic of the id, nullptr for none
 */
static void
add_granted_id(const ocs::tom::List<ocs::tom::GRU> gru_list, const char *name, const char *host,
               const char *id, const char *devices) {
   ocs::tom::Element<ocs::tom::GRU> gru = gru_list_search(gru_list, name, host);
   if (!gru) {
      auto new_gru = ocs::tom::ElementPtr<ocs::tom::GRU>::create();
      new_gru->set<GRU_name>(name);
      new_gru->set<GRU_host>(ocs::tom::Host(host));
      new_gru->set<GRU_type>(
         static_cast<uint32_t>(ocs::GrantedResources::Type::GRU_RESOURCE_MAP_TYPE));
      gru_list.push_back(std::move(new_gru));
      gru = gru_list_search(gru_list, name, host);
   }
   ocs::tom::Element<ocs::tom::RESL> resl =
      gru.emplace_back_in<GRU_resource_map_list, RESL_value>(id);
   resl.set<RESL_amount>(1);
   if (devices != nullptr) {
      auto prop = ocs::tom::ElementPtr<ocs::tom::CE>::create();
      prop->set<CE_name>(LOAD_ATTR_DEVICES);
      prop->set<CE_stringval>(devices);
      resl.get_or_create<RESL_properties>("properties").push_back(std::move(prop));
   }
}

/**
 * @brief The access modes of the devices of the granted RSMAP ids are merged to the widest per
 *        path, as sge_execd writes them to devices_allow (CS-3398).
 */
static void
test_device_merge() {
   // T24: two modes of one device are merged to the widest; no mode means read access
   CHECK(24, "access modes are merged to the widest",
         gru_merge_device_mode("", "") == "" && gru_merge_device_mode("", "w") == "rw" &&
         gru_merge_device_mode("r", "w") == "rw" && gru_merge_device_mode("w", "w") == "w" &&
         gru_merge_device_mode("rw", "r") == "rw" && gru_merge_device_mode("r", "") == "r");

   // T25: the format of sge_execd's devices_allow line: ';' separated, a device without a mode
   // stays without one, empty entries are skipped
   {
      auto grus = ocs::tom::ListPtr<ocs::tom::GRU>::create("granted");
      add_granted_id(*grus, "gpu", "hostA", "gpu0", ";/dev/nvidiactl;;/dev/nvidia0:rw;");
      std::map<std::string, std::string> device_modes;
      gru_list_add_devices(device_modes, *grus);
      CHECK(25, "the devices_allow format keeps a device without a mode",
            gru_devices_to_string(device_modes, ';', false) == "/dev/nvidia0:rw;/dev/nvidiactl");
   }

   // T26: a device the filter refuses is left out, and the filter gets the map name and the id
   {
      auto grus = ocs::tom::ListPtr<ocs::tom::GRU>::create("granted");
      add_granted_id(*grus, "gpu", "hostA", "gpu0", "/dev/nvidia0:rw;bad device:r");
      std::map<std::string, std::string> device_modes;
      std::string refused;
      auto accept = [&refused](const std::string &path, const char *rsmap_name, const char *id) {
         if (path == "bad device") {
            refused = std::string(rsmap_name) + "/" + id;
            return false;
         }
         return true;
      };
      gru_list_add_devices(device_modes, *grus, accept);
      CHECK(26, "a refused device is left out",
            gru_devices_to_string(device_modes, ' ', true) == "/dev/nvidia0:rw" &&
            refused == "gpu/gpu0");
   }
}

/**
 * @brief The devices of the granted RSMAP ids, merged per host, as qstat -j shows them (CS-2712).
 */
static void
test_granted_devices() {
   // T27: the devices of all ids on a host are merged, sorted by path, every one with its mode
   {
      auto grus = ocs::tom::ListPtr<ocs::tom::GRU>::create("granted");
      add_granted_id(*grus, "gpu", "hostA", "gpu0", "/dev/nvidia0:rw;/dev/nvidiactl");
      add_granted_id(*grus, "gpu", "hostA", "gpu1", "/dev/nvidiactl:r;/dev/nvidia1:rw");
      const std::string devices = gru_list_get_devices_string(*grus, {"hostA"});
      CHECK(27, "the devices of one host are merged and sorted",
            devices == "hostA=(/dev/nvidia0:rw /dev/nvidia1:rw /dev/nvidiactl:r)");
   }

   // T28: each host shows only its own devices, in the order of the hosts; a host without
   // devices is left out
   {
      auto grus = ocs::tom::ListPtr<ocs::tom::GRU>::create("granted");
      add_granted_id(*grus, "gpu", "hostB", "gpu0", "/dev/nvidia0:rw");
      add_granted_id(*grus, "gpu", "hostA", "gpu3", "/dev/nvidia3:w");
      add_granted_id(*grus, "nic", "hostA", "nic0", nullptr);
      add_granted_id(*grus, "nic", "hostC", "nic0", nullptr);
      const std::string devices = gru_list_get_devices_string(*grus, {"hostA", "hostB", "hostC"});
      CHECK(28, "every host shows its own devices",
            devices == "hostA=(/dev/nvidia3:w),hostB=(/dev/nvidia0:rw)");
   }

   // T29: a global grant applies on every host, unless the host has a grant of its own
   {
      auto grus = ocs::tom::ListPtr<ocs::tom::GRU>::create("granted");
      add_granted_id(*grus, "lic", "global", "l0", "/dev/lic0:r");
      add_granted_id(*grus, "lic", "hostB", "l1", "/dev/lic1:r");
      const std::string devices = gru_list_get_devices_string(*grus, {"hostA", "hostB"});
      CHECK(29, "a global grant applies on hosts without an own grant",
            devices == "hostA=(/dev/lic0:r),hostB=(/dev/lic1:r)");
   }

   // T30: no devices, no granted resources, no hosts: an empty string
   {
      auto grus = ocs::tom::ListPtr<ocs::tom::GRU>::create("granted");
      add_granted_id(*grus, "gpu", "hostA", "gpu0", nullptr);
      CHECK(30, "no devices give an empty string",
            gru_list_get_devices_string(*grus, {"hostA"}).empty() &&
            gru_list_get_devices_string(nullptr, {"hostA"}).empty() &&
            gru_list_get_devices_string(*grus, {}).empty());
   }
}

/**
 * @brief Module-test entry point; runs the scenarios through the shared frame.
 * @param argc argument count, see ocs_module_test.h for the frame's options
 * @param argv argument vector
 * @return 0 if all checks pass, 1 otherwise, 2 on a usage error
 */
int main(int argc, char *argv[]) {
   // CS-3493: a private cell with the bootstrap file, so that the test needs no installed one
   const ocs::test::PrivateCell cell("test_sgeobj_rsmap");
   if (!cell.ok()) {
      printf("FAIL  cannot create a private cell\n");
      return 1;
   }

   ocs::module_test::install_gcs_model();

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
      {"RSMAP-03", "check mode of the resource map debiting (CS-3124)",
       "host_debit_rsmap() with just_check only answers whether an id still fits; it compares the "
       "utilized and the requested amount with the configured one and leaves the host unchanged",
       {"check an id already in use", "check a free id", "check an amount above the configured one",
        "check an id the host does not configure and a resource it does not utilize",
        "check an id of amount 2 with 1 in use"},
       "the id in use and the amount above the configuration do not fit, the free id fits, the "
       "utilization of the host is unchanged, unconfigured ids and unutilized resources are not judged, "
       "and the partly used id takes 1 more",
       {}, {17, 18, 19, 20, 21, 22, 23}, test_debit_check_mode},
      {"RSMAP-04", "merge of the device access modes of granted resource map ids (CS-3398)",
       "the devices of the RSMAP ids granted on a host are merged to the widest access mode per "
       "path, a device without a mode grants read access; sge_execd writes them to devices_allow",
       {"merge access modes",
        "write the devices_allow format",
        "filter a device"},
       "the modes are merged to the widest, a device without a mode and one with w give rw, the "
       "devices_allow format keeps a device without a mode, a refused device is left out",
       {}, {24, 25, 26}, test_device_merge},
      {"RSMAP-05", "devices of the granted resource map ids in qstat -j (CS-2712)",
       "the devices of the RSMAP ids granted to a job are shown per host as "
       "host=(path:mode ...), as qstat -j shows them",
       {"show the devices of one host",
        "show the devices of several hosts, with a global grant",
        "show a job without devices"},
       "every host shows only the devices that apply on it, sorted by path and each with its "
       "mode; no devices give an empty string",
       {}, {27, 28, 29, 30}, test_granted_devices},
   });
}
