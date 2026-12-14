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
 * @brief The product version and its compatibility rules
 */

#include <vector>
#include <tuple>
#include <cctype>
#include <string_view>

#include "tom/ocs_Types.h"
#include "../uti/ocs_parse_number.h"
#include "../uti/sge_log.h"
#include "../uti/sge_rmon_macros.h"
#include "sge_answer.h"

#include "../sgeobj/ocs_Version.h"
#include "../../daemons/qmaster/msg_qmaster.h"

#include "uti/ocs_Bits.h"

#ifdef ADD_COPYRIGHT
#  include "copyright.h"
#endif

// @todo CHANGE THE VERSION NUMBERS HERE. ADD A NEW VERSION TO THE LIST BELOW IF PACKING OR THE OBJECT MODEL CHANGES.
// change dist/inst_sge also!
/// Major release number; the first component of the version string
#define OCS_VERSION_MAJOR 9
/// Minor release number; the second component of the version string
#define OCS_VERSION_MINOR 2
/// Patch level; the third component of the version string
#define OCS_VERSION_PATCH 0
/// Release-stage suffix appended to the version string, e.g. `prealpha`
#define OCS_VERSION_SUFFIX "prealpha"

/// The human readable version, assembled from the four macros above
const std::string OCS_VERSION_STRING{std::to_string(OCS_VERSION_MAJOR) + "."
         + std::to_string(OCS_VERSION_MINOR) + "." + std::to_string(OCS_VERSION_PATCH) + OCS_VERSION_SUFFIX};

// When you change this the also add an entry to the table below
/// The release part of the version word; the low half identifies the release
#define OCS_VERSION_RELEASE 0x10009200

/**
 * @brief The bit that tells the two editions apart (CS-2635)
 *
 * Set in a build that carries the extensions, clear in one that does not.
 * Every value the table below ever held lies in `0x1000xxxx`, so the nibble
 * above the release is free and cannot collide with anything historical.
 *
 * `WITH_EXTENSIONS` rather than `ADD_GRIDWARE_COPYRIGHT`: both come out of the
 * same `PROJECT_FEATURES MATCHES "gcs-extensions"` branch today, but this one
 * names what the refusal is about -- the build that carries the extensions --
 * where the other names the branding.
 */
#define OCS_VERSION_EDITION_MASK 0x00010000

#ifdef WITH_EXTENSIONS
#  define OCS_VERSION_EDITION OCS_VERSION_EDITION_MASK
#else
#  define OCS_VERSION_EDITION 0
#endif

/**
 * @brief The version as a single comparable number, used in the GDI handshake
 *
 * Release and edition in one word, because the handshake compares it for
 * equality: with the edition in it, a client of one edition is refused by a
 * qmaster of the other in both directions, through the check that is already
 * there. Before CS-2635 this was the release alone, so the two editions of one
 * release considered each other compatible -- and the commercial one carries
 * object content the open source one cannot read.
 *
 * Add a matching entry to the version table below whenever this changes,
 * otherwise a peer cannot name this release in a mismatch message.
 */
const uint32_t OCS_VERSION{OCS_VERSION_RELEASE | OCS_VERSION_EDITION};

static const std::vector<std::tuple<uint32_t, std::string>> OCS_ALL_VERSIONS_VECTOR{
   { 0x10000000, "5.0"},
   { 0x10000001, "5.1"},
   { 0x10000002, "5.2"},
   { 0x10000003, "5.2.3"},
   { 0x100000F0, "5.3alpha1"},
   { 0x100000F1, "5.3beta1 without hashing"},
   { 0x100000F2, "5.3beta1"},
   { 0x100000F3, "5.3beta2"},
   { 0x100000F4, "5.3"},
   { 0x10000FFF, "6.0"},
   { 0x10001000, "6.0u3"},
   { 0x10001001, "6.0u4"},
   { 0x10001002, "6.0u8_2"},
   { 0x10002000, "6.1"},
   { 0x100020F0, "6.1AR_snapshot1"},
   { 0x10002001, "6.1u7"},
   { 0x100020F1, "6.2"},
   { 0x100020F2, "6.2u3"},
   { 0x100020F3, "6.2u4"},
   { 0x100020F4, "6.2u5alpha1"},
   { 0x100020F5, "6.2u5alpha2"},
   { 0x100020F6, "6.2u5beta1"},
   { 0x100020F7, "6.2u5beta2"},
   { 0x100020F8, "6.2u5beta2"},
   { 0x100020F8, "6.2u5"},
   { 0x10003000, "8.0.x Univa"},
   { 0x10003001, "8.0.x Some Gridengine"},
   // 9.0 and 9.1 had no edition split: both editions used the one number, so
   // these stay as they are. From 9.2 on the low value is the open source
   // edition and the one with the edition bit is the commercial one (CS-2635).
   { 0x10009000, "9.0.x Gridware Cluster Scheduler"},
   { 0x10009100, "9.1.x Gridware Cluster Scheduler"},
   { 0x10009200, "9.2.x Open Cluster Scheduler"},
   { 0x10019200, "9.2.x Gridware Cluster Scheduler"},
   { OCS_VERSION, OCS_VERSION_STRING},
};

/*
 * Both edition names exist in every build, because a mismatch message has to
 * name the PEER's edition and the peer is only known by its version word.
 * The product name of this build is one of the two.
 */
static const std::string OCS_EDITION_NAME_OPEN{"Open Cluster Scheduler"};
static const std::string OCS_EDITION_NAME_COMMERCIAL{"Gridware Cluster Scheduler"};

#ifdef ADD_GRIDWARE_COPYRIGHT
static const std::string &OCS_LONG_PRODUCT_NAME{OCS_EDITION_NAME_COMMERCIAL};
static const std::string OCS_SHORT_PRODUCT_NAME{"GCS"};
#else
static const std::string &OCS_LONG_PRODUCT_NAME{OCS_EDITION_NAME_OPEN};
static const std::string OCS_SHORT_PRODUCT_NAME{"OCS"};
#endif

/**
 * @brief The edition a version word belongs to
 * @param version the version word, this build's own or a peer's
 * @return the long product name of that edition
 */
static const std::string &
edition_name(const uint32_t version) {
   return ocs::uti::has_all(version, OCS_VERSION_EDITION_MASK) ? OCS_EDITION_NAME_COMMERCIAL
                                                    : OCS_EDITION_NAME_OPEN;
}

/**
 * @brief The version as it is shown to users
 * @return the version string
 */
std::string
ocs::Version::get_version_string() {
   return OCS_VERSION_STRING; // e.g "9.0.2alpha"
}

/**
 * @brief The version as a comparable number
 * @return the encoded version
 */
std::uint32_t
ocs::Version::get_version() {
   return OCS_VERSION;
}

/**
 * @brief The abbreviated product name
 * @return the short name
 */
std::string
ocs::Version::get_short_product_name() {
   return OCS_SHORT_PRODUCT_NAME;
}

/**
 * @brief The full product name
 * @return the long name
 */
std::string
ocs::Version::get_long_product_name() {
   return OCS_LONG_PRODUCT_NAME;
}

/**
 * @brief The version split into its parts
 * @return major, minor, patch level and the release suffix
 */
std::tuple<int, int, int, std::string>
ocs::Version::get_version_token() {
   std::string version = ocs::Version::get_version_string();
   size_t pos1 = version.find('.');
   size_t pos2 = version.find('.', pos1 + 1);
   size_t pos3 = version.find_first_not_of("0123456789", pos2 + 1);

   int major = 0;
   int minor = 0;
   int patch = 0;
   std::string suffix;
   // strict (CS-3423): each part must be a number; a version string that does not parse gives 0.0.0 instead of
   // an exception (std::stoi() threw on an empty part, e.g. "9..1")
   if (pos1 != std::string::npos && pos2 != std::string::npos) {
      const std::string_view view{version};
      if (ocs::uti::parse_number(view.substr(0, pos1), major) &&
          ocs::uti::parse_number(view.substr(pos1 + 1, pos2 - pos1 - 1), minor) &&
          ocs::uti::parse_number(view.substr(pos2 + 1, pos3 - pos2 - 1), patch)) {
         if (pos3 != std::string::npos) {
            suffix = version.substr(pos3);
         }
      } else {
         major = minor = patch = 0;
      }
   }

   return std::make_tuple(major, minor, patch, suffix);
}

/** @brief Return true if the version of the client matches the version of the server
 *
 * The message that might be added to the answer list will contain the product name and version if the client version
 * is known. Otherwise, it will just contain the version number.
 *
 * CS-2635: the version word carries the edition as well as the release, so this one
 * comparison refuses a client of the other edition too, in both directions. When only
 * the edition differs the two sides are of the same release and saying "your versions
 * differ" would send the administrator looking for the wrong thing, so that case gets
 * its own message. Everything else about the refusal is unchanged -- same function,
 * same STATUS_EVERSION, same answer list.
 *
 * @param alpp In case of a version mismatch, this list will be filled with an error message
 * @param version The version of the client
 * @param host The host name of the client
 * @param commproc The commproc ID of the client
 * @param id The ID of the client
 * @return false if the versions do not match. true otherwise
 */
bool
ocs::Version::do_versions_match(ocs::tom::ListPtr<ocs::tom::AN> *alpp, const uint32_t version, const char *host,
                                const char *commproc, const int id) {
   DENTER(TOP_LAYER);

   // Do the clients version match the servers version?
   if (version != get_version()) {

      // Same release, only the edition differs? Then say so - "your versions differ"
      // would be true but useless, both sides show the same release to their user.
      if (ocs::uti::clear_bits(version, OCS_VERSION_EDITION_MASK) ==
          ocs::uti::clear_bits(get_version(), OCS_VERSION_EDITION_MASK)) {
         WARNING(MSG_GDI_WRONG_EDITION_SSISSS, host, commproc, id,
                 edition_name(version).c_str(), edition_name(get_version()).c_str(),
                 get_version_string().c_str());
         answer_list_add(alpp, SGE_EVENT, STATUS_EVERSION, ANSWER_QUALITY_ERROR);
         DRETURN(false);
      }

      // find the version string for the client version
      std::string client_version;
      bool found = false;
      for (const auto& elem : OCS_ALL_VERSIONS_VECTOR) {
         if (version == std::get<0>(elem)) {
            client_version = std::get<1>(elem);
            found = true;
         }
      }

      // If we know the version string we can print it a specific warning message
      // otherwise we just print the version ID
      if (found) {
         WARNING(MSG_GDI_WRONG_GDI_SSISS, host, commproc, id, client_version.c_str(), get_version_string().c_str());
      } else {
         WARNING(MSG_GDI_WRONG_GDI_SSIUS, host, commproc, id, version, get_version_string().c_str());
      }
      answer_list_add(alpp, SGE_EVENT, STATUS_EVERSION, ANSWER_QUALITY_ERROR);
      DRETURN(false);
   }
   DRETURN(true);
}



#if !(ADD_COPYRIGHT || ADD_HPC_GRIDWARE_COPYRIGHT)
/// Acknowledgement of the Sun Microsystems code donation, printed by `-help`
extern const char SFLN_ELN[]{"\n\
   Cluster Scheduler is based on code donated by Sun Microsystems.\n\
   The copyright is owned by Sun Microsystems and other contributors.\n\
   It has been made available to the open source community under the SISSL license.\n\
   For further information and the latest news visit: @fBhttp://gridengine.sunsource.net\n\n"};

/// Acknowledgement of the Florida State University DQS program
extern const char DQS_ACK[]{"\n\
We would like to acknowledge and thank the efforts of the\n\
Florida State University in creating the DQS program.\n"};

#endif

#ifndef ADD_HPC_GRIDWARE_COPYRIGHT

/// The full SISSL license text, printed on request
extern const char SISSL[]{"\n\
The Contents of this file are made available subject to the terms of\n\
the Sun Industry Standards Source License Version 1.2\n\
\n\
Sun Microsystems Inc., March, 2001\n\
\n\
\n\
Sun Industry Standards Source License Version 1.2\n\
=================================================\n\
The contents of this file are subject to the Sun Industry Standards\n\
Source License Version 1.2 (the \"License\"); You may not use this file\n\
except in compliance with the License. You may obtain a copy of the\n\
License at http://gridengine.sunsource.net/Gridengine_SISSL_license.html\n\
\n\
Software provided under this License is provided on an \"AS IS\" basis,\n\
WITHOUT WARRANTY OF ANY KIND, EITHER EXPRESSED OR IMPLIED, INCLUDING,\n\
WITHOUT LIMITATION, WARRANTIES THAT THE SOFTWARE IS FREE OF DEFECTS,\n\
MERCHANTABLE, FIT FOR A PARTICULAR PURPOSE, OR NON-INFRINGING.\n\
See the License for the specific provisions governing your rights and\n\
obligations concerning the Software.\n\
\n\
The Initial Developer of the Original Code is: Sun Microsystems, Inc.\n\
\n\
Copyright: 2001 by Sun Microsystems, Inc.\n\
\n\
All Rights Reserved.\n"};

#endif
