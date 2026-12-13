#pragma once
/*___INFO__MARK_BEGIN__*/
/*************************************************************************
 * 
 *  The Contents of this file are made available subject to the terms of
 *  the Sun Industry Standards Source License Version 1.2
 * 
 *  Sun Microsystems Inc., March, 2001
 * 
 * 
 *  Sun Industry Standards Source License Version 1.2
 *  =================================================
 *  The contents of this file are subject to the Sun Industry Standards
 *  Source License Version 1.2 (the "License"); You may not use this file
 *  except in compliance with the License. You may obtain a copy of the
 *  License at http://gridengine.sunsource.net/Gridengine_SISSL_license.html
 * 
 *  Software provided under this License is provided on an "AS IS" basis,
 *  WITHOUT WARRANTY OF ANY KIND, EITHER EXPRESSED OR IMPLIED, INCLUDING,
 *  WITHOUT LIMITATION, WARRANTIES THAT THE SOFTWARE IS FREE OF DEFECTS,
 *  MERCHANTABLE, FIT FOR A PARTICULAR PURPOSE, OR NON-INFRINGING.
 *  See the License for the specific provisions governing your rights and
 *  obligations concerning the Software.
 * 
 *   The Initial Developer of the Original Code is: Sun Microsystems, Inc.
 * 
 *   Copyright: 2001 by Sun Microsystems, Inc.
 * 
 *   All Rights Reserved.
 * 
 *  Portions of this software are Copyright (c) 2024 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief Hash tables over list fields
 */

#include <cstddef>
#include <cstdint>

#include "uti/sge_dstring.h"

#include "tom/ocs_Types.h"
#include "tom/detail/ocs_HashP.h"

namespace ocs::tom::detail {
   /**
    * @brief The key of a hash table lookup or entry: the value as the table takes it, with its length if known
    *
    * The length is given for a host key, which ocs_hostcpy_upper() measures while it normalises the name; a
    * key without it is measured where its table needs the length. A key is always built explicitly, so that a
    * host name cannot become a key without its normalisation.
    */
   struct HashKey {
      static constexpr std::size_t unknown = static_cast<std::size_t>(-1); ///< the length is not known

      const void *ptr = nullptr; ///< pointer to the number, or to the NUL-terminated characters
      std::size_t len = unknown; ///< number of characters of a string or host key, or #unknown

      /** @brief No key: a nullptr, which stands for an unset string or host */
      constexpr HashKey() = default;

      /**
       * @brief A key
       * @param key pointer to the number, or to the NUL-terminated characters
       * @param length the number of characters, or #unknown
       */
      constexpr explicit HashKey(const void *key, const std::size_t length = unknown) : ptr(key), len(length) {}
   };

   tom_htable hash_create(const ocs::tom::FieldDescr *dp, int pos, std::size_t reserve);

   tom_htable hash_build(const ocs::tom::ListData *lp, int pos);

   tom_htable hash_lookup_table(const ocs::tom::ListData *lp, int pos);

   void hash_set_min_elems(uint32_t n);

   void hash_set_min_elems_host(uint32_t n);

   void hash_set_min_elems_string(uint32_t n);

   int hash_new(ocs::tom::ListData *lp, int name, bool unique);

   int hash_new_check(ocs::tom::ListData *lp, int nm, bool unique);

   void hash_insert(const ocs::tom::ElementData *ep, HashKey key, tom_htable ht, bool unique);

   void hash_insert_changed(const ocs::tom::ElementData *ep, int pos);

   void hash_remove(const ocs::tom::ElementData *ep, int pos);

   void hash_elem(const ocs::tom::ElementData *ep);

   void hash_remove_elem(const ocs::tom::ElementData *ep);

   ocs::tom::ElementData *hash_first(tom_htable ht, HashKey key, bool unique, const void **iterator);

   ocs::tom::ElementData *hash_next(tom_htable ht, const void **iterator);

   bool hash_init_slots(ocs::tom::ListData *lp, bool hashable);

   void hash_free_tables(ocs::tom::ListData *lp);

   void hash_free_slots(ocs::tom::ListData *lp);

   HashKey hash_key(const ocs::tom::ElementData *ep, int pos, char *host_key);

   const char *hash_statistics(tom_htable ht, dstring *buffer);

   void hash_recreate_after_sort(ocs::tom::ListData *lp);
} // namespace ocs::tom::detail
