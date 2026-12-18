#pragma once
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
 * @brief The parameters of a qconf action procedure (CS-2962)
 *
 * An action is a qconf switch that changes objects in qmaster without handing
 * object texts over, as the write procedure does: `-purge` removes host specific
 * values from a queue (CS-2948), `-au`/`-du` and their reserved-list siblings
 * change the entries of access lists (CS-2959). Each used to be a client-side
 * read-modify-write; as an action the change runs where the objects are stored,
 * under the lock.
 *
 * What an action needs is what the user typed, so the parameters are the name
 * of the action - the sub-procedure name the dispatch table is keyed by - and a
 * set of named string arguments. Shared by both halves: the client fills them,
 * qmaster reads them back. The model and the providers live in
 * ocs_QConfActionServer.h.
 */

#include <string>

#include "tom/ocs_Types.h"
#include "gdi/ocs_gdi_Packet.h"
#include "uti/ocs_ProgName.h"
#include "tom/ocs_List.h"
#include "sgeobj/tom/ocs_tom_VA.h"

#include "../../ocs_ProcedureParameter.h"

namespace ocs {

   /** @brief The name of an action and its arguments
    * @ingroup libprocedure
    */
   class QConfActionParameter : public ProcedureParameter {
   public:
      // the actions
      static constexpr auto QUEUE_PURGE = "queue_purge";         ///< `-purge` (CS-2948)
      static constexpr auto USERSET_MEMBERS = "userset_members"; ///< `-au`/`-du`/`-am`/`-ao`/`-dm`/`-do` (CS-2959)
      static constexpr auto USAGE_CLEAR = "usage_clear";         ///< `-clearusage` (CS-2963), ARG_DRY only (CS-3612)
      static constexpr auto SHARETREE_NODES = "sharetree_nodes"; ///< `-astnode`/`-mstnode`/`-dstnode` (CS-2966)
      static constexpr auto OBJECT_DELETE = "object_delete";     ///< `-d<obj>`/`-D<obj>`, `-de`, `-dconf`, `-dstree` (CS-2983)
      static constexpr auto HGROUP_MEMBERS = "hgroup_members";   ///< `-ah`/`-as`/`-dh`/`-ds` (CS-2985)

      // the arguments of QUEUE_PURGE
      static constexpr auto ARG_QUEUE = "queue";           ///< the cluster queue
      static constexpr auto ARG_ATTRIBUTES = "attributes"; ///< comma separated attribute names, wildcards allowed
      static constexpr auto ARG_DOMAIN = "domain";         ///< the host or host group whose values are removed

      // the arguments of USERSET_MEMBERS
      static constexpr auto ARG_USERS = "users";           ///< comma separated user names
      static constexpr auto ARG_LISTS = "lists";           ///< comma separated access list names
      static constexpr auto ARG_ADD = "add";               ///< ARG_TRUE to add the users or hosts, anything else
                                                            ///< removes them

      // the arguments of HGROUP_MEMBERS, and ARG_ADD
      static constexpr auto ARG_HOSTS = "hosts";           ///< the members, one per line: host names resolved by the
                                                            ///< client, host group references and matchers as typed
      static constexpr auto ARG_GROUP = "group";           ///< the reserved host group, `@admin_hosts` or `@submit_hosts`

      // the arguments of SHARETREE_NODES
      static constexpr auto ARG_NODES = "nodes";           ///< the node list as typed, "path=shares,..." or "path,..."
      static constexpr auto ARG_OPERATION = "operation";   ///< OP_ADD, OP_MODIFY or OP_DELETE
      static constexpr auto OP_ADD = "add";                ///< `-astnode`: set the shares, add a missing node
      static constexpr auto OP_MODIFY = "modify";          ///< `-mstnode`: set the shares of existing nodes
      static constexpr auto OP_DELETE = "delete";          ///< `-dstnode`: delete leaf nodes

      // the arguments of OBJECT_DELETE; the object type is the target the request is addressed to
      static constexpr auto ARG_NAMES = "names";           ///< the names, one per line; none for the share tree
      static constexpr auto ARG_SOURCES = "sources";       ///< for each name the file it was read from, one per
                                                            ///< line; empty for a name list
      static constexpr auto ARG_SKIP_MISSING = "skip_missing"; ///< ARG_TRUE: a name that does not exist is a
                                                                ///< warning and is skipped, as for "-D<obj>"
      static constexpr auto ARG_DRY = "dry";               ///< ARG_TRUE: report what would be deleted, delete nothing;
                                                            ///< also USAGE_CLEAR's only argument (CS-3612)
      static constexpr char LINE_SEPARATOR = '\n';        ///< separates the names and the sources

      static constexpr auto ARG_TRUE = "1";                ///< the value of a set flag argument

   private:
      static constexpr auto ACTION_ARGS = "action_args";   ///< the bundle entry holding the arguments
      ocs::tom::ListPtr<ocs::tom::VA> args_;                ///< VA_variable the name, VA_value the value

   public:
      /** @brief Build the parameters of one action on the client side
       *
       * The procedure name has to be the program's: it is the first half of the
       * key the dispatch table is looked up by. The action is the second half.
       *
       * @param action the action, one of the constants above
       */
      explicit QConfActionParameter(const char *action) : ProcedureParameter(to_cstr(QCONF), nullptr) {
         set_sub_procedure_name(action);
      }

      /** @brief Rebuild the parameters inside qmaster from the request bundle
       * @param bundle the request bundle received over GDI
       * @param packet the client request
       */
      explicit QConfActionParameter(const ocs::tom::List<ocs::tom::SPP> bundle, gdi::Packet *packet)
         : ProcedureParameter("", packet) {
         QConfActionParameter::set_bundle(bundle);
      }

      ~QConfActionParameter() override = default;

      QConfActionParameter(const QConfActionParameter &) = delete;
      QConfActionParameter &operator=(const QConfActionParameter &) = delete;

      /** @brief Set one argument, replacing a value it already has
       * @param name the argument, one of the ARG_ constants
       * @param value its value, as the user typed it
       */
      void set_arg(const char *name, const std::string &value);

      /** @brief Read one argument
       * @param name the argument, one of the ARG_ constants
       * @return its value; empty when it was not set, or set to an empty string
       */
      [[nodiscard]] std::string get_arg(const char *name) const;

      ocs::tom::ListPtr<ocs::tom::SPP> get_bundle() override;

      void set_bundle(ocs::tom::List<ocs::tom::SPP> bundle) override;
   };
}
