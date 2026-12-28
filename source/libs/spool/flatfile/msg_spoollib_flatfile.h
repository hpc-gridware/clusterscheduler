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
 *  Portions of this software are Copyright (c) 2024-2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief Message catalogue of the flatfile spooling backend
 */

// clang-format off

/* 
 * libs/spool/sge_spooling_flatfile.c
 */

#define MSG_FLATFILE_NODATATOSPOOL           _MESSAGE(62000, _("no data available for spooling"))
#define MSG_FILE_ERRORCLOSEINGX_S            _MESSAGE(62001, _("error closing " SFN))
#define MSG_FILE_ERROROPENINGX_S             _MESSAGE(62002, _("error opening " SFN))
#define MSG_UNKNOWNATTRIBUTENAME_S           _MESSAGE(62003, _("unknown attribute name " SFQ))
#define MSG_DONTKNOWHOWTOHANDLELIST_S        _MESSAGE(62004, _("don't know how to handle sublist " SFQ))
#define MSG_FLATFILE_ATTRIBISMISSING_S       _MESSAGE(62005, _("required attribute " SFQ " is missing"))
#define MSG_FLATFILE_DUPLICATEATTRIB_S       _MESSAGE(62006, _("attribute " SFQ " appears more than once"))
#define MSG_PARSINGOBJECTNOATTRIBUTE_D       _MESSAGE(62007, _("line %d should begin with an attribute name"))
#define MSG_PARSINGOBJECTNAMEVALUESEP_SD     _MESSAGE(62008, _(SFQ " is the only character allowed between the attribute name and the value in line %d"))
#define MSG_PARSINGOBJECTUNKNOWNTRAILER_DS   _MESSAGE(62009, _("unrecognized characters after the attribute values in line %d: " SFQ))
#define MSG_PARSINGLISTBADRECORDSTART_DS     _MESSAGE(62010, _("each value in the attribute value list in line %d should begin with " SFQ))
#define MSG_PARSINGLISTBADRECORDEND_DS       _MESSAGE(62011, _("each value in the attribute value list in line %d should end with " SFQ))
#define MSG_PARSINGLISTBADRECORDSEP_DS       _MESSAGE(62012, _("values in the attribute value list in line %d should be separated by " SFQ))
#define MSG_FLATFILE_ERROR_READINGFILE_S     _MESSAGE(62013, _("error reading file: " PFQMAX))
#define MSG_SPOOL_INCORRECTSPOOLDIRPATH      _MESSAGE(62014, _("incorrect path given for the spool directory"))
#define MSG_SPOOL_SPOOLDIRDOESNOTEXIST_S     _MESSAGE(62016, _("spool directory " PFQMAX " does not exist"))
#define MSG_SPOOL_GLOBALCONFIGNOTDELETED     _MESSAGE(62017, _("the global configuration must not be deleted"))
#define MSG_SPOOL_SCHEDDCONFIGNOTDELETED     _MESSAGE(62018, _("the scheduler configuration must not be deleted"))
#define MSG_MUST_BE_POSITIVE_VALUE_S         _MESSAGE(62019, _("parameter " SFQ " must be a positive number"))
#define MSG_RSMAP_INCONSISTENTAMOUNT_SSUU    _MESSAGE(62020, _("RSMAP " SFQ " value " SFQ " has amount " sge_u32 " but " sge_u32 " elements "))
#define MSG_SPOOL_UNSAFE_KEY_S               _MESSAGE(62021, _("refusing to spool object with unsafe key " SFQ " (must be a relative path whose components are not empty and do not start with '.')"))
#define MSG_SPOOL_LEGACYCLASSICPARAMS        _MESSAGE(62022, _("obsolete classic spooling parameter format: expected a single spool directory path, but the bootstrap file still uses the legacy common_dir;spool_dir form - please migrate it"))
// Deliberately "not supported", not "not yet implemented": the XML and packed formats are frozen. The existing
// XML-producing commands stay for compatibility, but nothing new is added - JSON is the supported
// structured format.
#define MSG_SPOOL_FORMATNOTSUPPORTED_S       _MESSAGE(62023, _("spooling format " SFQ " is not supported - use JSON for structured output"))
#define MSG_RSMAP_CHARACTERISTIC_UNCLOSED_SS _MESSAGE(62024, _("RSMAP " SFQ " id " SFQ " has an unclosed characteristics block, expected ']'"))
#define MSG_RSMAP_CHARACTERISTIC_NO_EQ_SSS   _MESSAGE(62025, _("RSMAP " SFQ " id " SFQ " has malformed characteristic " SFQ ", expected name=value"))
#define MSG_RSMAP_CHARACTERISTIC_ON_RANGE_SS _MESSAGE(62026, _("RSMAP " SFQ " range " SFQ " does not allow characteristics; list ids explicitly"))
#define MSG_RSMAP_CHARACTERISTIC_CONFLICT_SS _MESSAGE(62027, _("RSMAP " SFQ " id " SFQ ": characteristics differ across occurrences of the same id; all occurrences must carry identical characteristics (or all be bare)"))
#define MSG_RSMAP_CHARACTERISTIC_NOT_AVAILABLE_SS _MESSAGE(62028, _("RSMAP " SFQ " id " SFQ ": per-instance characteristics are not available in OCS"))
#define MSG_FLATFILE_ERROR_READINGTEXT       _MESSAGE(62029, _("error reading the object text"))
#define MSG_SPOOL_CANNOT_RESTRICT_MODE_SS    _MESSAGE(62030, _("cannot restrict the permissions of " SFQ " to the owner: " SFN))
#define MSG_FLATFILE_INVALIDNUMBER_SS        _MESSAGE(62031, _("value " SFQ " of field " SFQ " is not a number in the range of the field"))
#define MSG_FLATFILE_UNKNOWNWORD_SS          _MESSAGE(62032, _("value " SFQ " of field " SFQ " is not one of the words of the field"))
#define MSG_FLATFILE_CANNOTWRITEFIELD_S      _MESSAGE(62033, _("cannot write field " SFQ))
#define MSG_RSMAP_TOOMANYIDS_SSUU            _MESSAGE(62034, _("RSMAP " SFQ " value " SFQ " has amount " sge_u32 ", which exceeds the limit of " sge_u32 " ids"))
// CS-3483: a JSON spool file or input without any content
#define MSG_FLATFILE_EMPTYJSON_S             _MESSAGE(62035, _("the JSON input " SFQ " is empty"))
// CS-3484: the first field of an object is a number field without a value
#define MSG_FLATFILE_NOVALUE_S               _MESSAGE(62036, _("attribute " SFQ " has no value"))
// CS-3727: the share tree reader attaches the nodes by their id and childnodes values
#define MSG_FLATFILE_STREE_DUPLICATEID_U     _MESSAGE(62037, _("share tree: node id " sge_u32 " is used by more than one node"))
#define MSG_FLATFILE_STREE_UNKNOWNCHILD_UU   _MESSAGE(62038, _("share tree: node " sge_u32 " names child node " sge_u32 ", but no node has this id"))
#define MSG_FLATFILE_STREE_TWOPARENTS_U      _MESSAGE(62039, _("share tree: node " sge_u32 " is named as child node more than once"))
#define MSG_FLATFILE_STREE_ROOTASCHILD_U     _MESSAGE(62040, _("share tree: the root node " sge_u32 " is named as child node"))
#define MSG_FLATFILE_STREE_UNREACHABLE_U     _MESSAGE(62041, _("share tree: node " sge_u32 " is not a child node of any node of the tree"))
#define MSG_RSMAP_SHARED_BAD_VALUE_SSS       _MESSAGE(62042, _("RSMAP " SFQ " id " SFQ ": shared=" SFQ " is not valid, it must be a number greater than 0"))
#define MSG_RSMAP_SHARED_REPEATED_SS         _MESSAGE(62043, _("RSMAP " SFQ " id " SFQ ": an id given with shared= must appear only once"))

// clang-format on
