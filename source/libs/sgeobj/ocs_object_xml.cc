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
 * Portions of this code are Copyright 2011 Univa Corporation.
 * 
 *  Portions of this software are Copyright (c) 2023-2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief Rendering objects as XML, for the clients' `-xml` switch
 *
 * Values are XML escaped as they are added, so callers pass plain text
 * throughout.
 *
 * @see ocs_object_xml.h
 */

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ostream>
#include <string>

#include "uti/sge_dstring.h"
#include "uti/sge_log.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_time.h"
#include "uti/ocs_TerminationManager.h"
#include "uti/sge_stdlib.h"
#include "uti/ocs_OutputBuffer.h"

#include "tom/ocs_Types.h"

#include "sgeobj/tom/ocs_tom_all.h"
#include "sgeobj/ocs_EscapedString.h"
#include "sgeobj/ocs_object_xml.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_Model.h"
#include "tom/ocs_Raw.h"
#include "sgeobj/tom/ocs_tom_XMLA.h"
#include "sgeobj/tom/ocs_tom_XMLE.h"
#include "sgeobj/tom/ocs_tom_XMLS.h"
#include "sgeobj/tom/ocs_tom_XMLH.h"

static void lWriteElemXML_(ocs::tom::ConstRawElement ep, int nesting_level, ocs::OutputBuffer &out);

static void lWriteListXML_(ocs::tom::ConstRawList lp, int nesting_level, ocs::OutputBuffer &out,
                           const char *entry_name = nullptr);

static bool lAttributesToString_(ocs::tom::ConstList<ocs::tom::XMLA> attr_list, dstring *attr);

static void lWriteXMLHead_(ocs::tom::ConstElement<ocs::tom::XMLH> ep, int nesting_level, ocs::OutputBuffer &out);

static ocs::tom::Element<ocs::tom::XMLE> append_Attr_S(ocs::tom::List<ocs::tom::XMLE> attributeList, const char *name,
                                                       const char *value);

/**
 * @brief Check whether a list name can be written as XML element name
 *
 * A name is accepted if it starts with a letter or an underscore and contains only letters,
 * digits, underscores, hyphens and dots. Names with a colon are not accepted as they would
 * name a namespace prefix.
 *
 * @param name the list name, may be nullptr
 * @return true if the name is a valid XML element name, false otherwise
 */
static bool
xml_is_element_name(const char *name) {
   DENTER(TOM_LAYER);

   if (name == nullptr || name[0] == '\0') {
      DRETURN(false);
   }
   if (!isalpha(static_cast<unsigned char>(name[0])) && name[0] != '_') {
      DRETURN(false);
   }
   for (const char *c = name + 1; *c != '\0'; c++) {
      if (!isalnum(static_cast<unsigned char>(*c)) && *c != '_' && *c != '-' && *c != '.') {
         DRETURN(false);
      }
   }
   DRETURN(true);
}

/**
 * @brief The element name of the entries of a list field
 *
 * The entries of a list used to be written with the name of the list, which depends on the code
 * that created it: the same field had different names depending on how a job was submitted or
 * modified (qsub, qrsh, qalter, JSV). The fields below keep the name the entries of a job
 * submitted with qsub have, the entries of any other list field are written as element.
 * detailed_job_info.xsd describes the same names.
 *
 * @param nm the list field
 * @return the element name of its entries
 */
static const char *
xml_list_entry_name(const int nm) {
   DENTER(TOM_LAYER);

   const char *name = "element";
   switch (nm) {
      case JB_stdout_path_list:
      case JB_stderr_path_list:
      case JB_stdin_path_list:
      case JB_shell_list:
         name = "path_list";
         break;
      case JB_env_list:
         name = "job_sublist";
         break;
      case JB_context:
         name = "context_list";
         break;
      case JB_mail_list:
         name = "mail_list";
         break;
      case JB_jid_predecessor_list:
         name = "job_predecessors";
         break;
      case JB_ja_ad_predecessor_list:
         name = "job_predecessors_ad";
         break;
      case JB_jid_successor_list:
      case JB_ja_ad_successor_list:
      case JB_request_set_list:
         name = "ulong_sublist";
         break;
      case JB_pe_range:
         name = "ranges";
         break;
      case JB_ja_structure:
      case JB_ja_n_h_ids:
      case JB_ja_u_h_ids:
      case JB_ja_s_h_ids:
      case JB_ja_o_h_ids:
      case JB_ja_a_h_ids:
         name = "task_id_range";
         break;
      case JB_path_aliases:
         name = "PathAliases";
         break;
      case JRS_hard_resource_list:
      case JRS_soft_resource_list:
         name = "qstat_l_requests";
         break;
      case JRS_hard_queue_list:
      case JRS_soft_queue_list:
         name = "destin_ident_list";
         break;
      case JAT_scaled_usage_list:
         name = "Events";
         break;
      case JAT_task_list:
         name = "task_list";
         break;
      case GRU_resource_map_list:
         name = "granted_rsmap_ids";
         break;
      case RESL_properties:
         name = "granted_properties";
         break;
      default:
         break;
   }
   DRETURN(name);
}

/**
 * @brief Create the root element of an XML document, without the elements nested in it
 *
 * The part of xml_getHead() that does not depend on the type of the nested
 * elements: the version, the name, the attributes and the schema reference.
 *
 * @param name the root element's tag name
 * @param attributes the root element's attributes; the document takes them over
 * @return the new document root
 */
ocs::tom::ElementPtr<ocs::tom::XMLH> ocs_xml_create_head(const char *name,
                                                         ocs::tom::ListPtr<ocs::tom::XMLA> &&attributes) {
   DENTER(TOM_LAYER);
   auto attribute_list = std::move(attributes);
   auto xml_head = ocs::tom::ElementPtr<ocs::tom::XMLH>::create();

   xml_head->set<XMLH_Version>("<?xml version='1.0'?>");
   xml_head->set<XMLH_Name>(name);
   xml_head->set<XMLH_Attribute>(std::move(attribute_list));
   xml_addAttribute(*xml_head, "xmlns:xsd",
                    "https://github.com/hpc-gridware/clusterscheduler/raw/master/source/dist/util/resources/"
                    "schemas/qstat/qstat.xsd");

   DRETURN(xml_head);
}

/**
 * @brief Add a double valued attribute to an XML element
 *
 * @param[in,out] xml_elem the element to add to
 * @param name the attribute name
 * @param value the value, rendered with `%f`
 */
void xml_addAttributeD(const ocs::tom::Element<ocs::tom::XMLE> xml_elem, const char *name, const double value) {
   DENTER(TOM_LAYER);
   DSTRING_STATIC(string, 512);
   xml_addAttribute(xml_elem, name, sge_dstring_sprintf(&string, "%f", value));
   DRETURN_VOID;
}

/**
 * @brief Add a string valued attribute to the attribute list of an XML head or element
 *
 * The value is XML escaped on the way in, so the caller passes plain text.
 * The attribute list is created when the element has none yet. An empty
 * handle aborts, as the former untyped function did for an element of a wrong
 * structure.
 *
 * @tparam F the attribute list field, `XMLH_Attribute` or `XMLE_Attribute`
 * @tparam T the object type of the element, deduced
 * @param[in,out] xml_elem the element to add to
 * @param name the attribute name
 * @param value the value
 */
template <auto F, ocs::tom::ObjectType T>
static void ocs_xml_add_attribute(const ocs::tom::Element<T> xml_elem, const char *name, const char *value) {
   DENTER(TOM_LAYER);

   if (!xml_elem) {
      CRITICAL("xml_addAttribute() called on an element of the wrong type");
      ocs::TerminationManager::trigger_abort();
      DRETURN_VOID;
   }

   dstring mod_value = DSTRING_INIT;
   const bool is_mod_value = escape_string(value, &mod_value);

   auto attr_elem = ocs::tom::ElementPtr<ocs::tom::XMLA>::create();
   attr_elem->set<XMLA_Name>(name);
   attr_elem->set<XMLA_Value>((is_mod_value ? sge_dstring_get_string(&mod_value) : ""));
   xml_elem.template get_or_create<F>("Attributes").push_back(std::move(attr_elem));

   sge_dstring_free(&mod_value);
   DRETURN_VOID;
}

/**
 * @brief Add a string valued attribute to an XML document head
 *
 * The value is XML escaped on the way in, so the caller passes plain text.
 *
 * @param[in,out] xml_elem the document head to add to
 * @param name the attribute name
 * @param value the value
 */
void xml_addAttribute(const ocs::tom::Element<ocs::tom::XMLH> xml_elem, const char *name, const char *value) {
   DENTER(TOM_LAYER);
   ocs_xml_add_attribute<XMLH_Attribute>(xml_elem, name, value);
   DRETURN_VOID;
}

/**
 * @brief Add a string valued attribute to an XML element
 *
 * The value is XML escaped on the way in, so the caller passes plain text.
 *
 * @param[in,out] xml_elem the element to add to
 * @param name the attribute name
 * @param value the value
 */
void xml_addAttribute(const ocs::tom::Element<ocs::tom::XMLE> xml_elem, const char *name, const char *value) {
   DENTER(TOM_LAYER);
   ocs_xml_add_attribute<XMLE_Attribute>(xml_elem, name, value);
   DRETURN_VOID;
}

/**
 * @brief Write a list to a stream
 *
 * Write a list to a stream in XML format. The list holds elements of any
 * type; an XML element to be printed is written as its tag, any other element
 * field by field, wrapped into a tag named @p entry_name or, without one, after the list.
 *
 * @param lp the list, of any type; an empty handle writes nothing
 * @param nesting_level current nesting level
 * @param[out] out the buffer to append to
 * @param entry_name the tag of the entries that are no XML elements, nullptr for the list name
 *
 * @note MT-NOTE: is thread safe, works only on the objects which are passed in
 */
static void lWriteListXML_(const ocs::tom::ConstRawList lp, const int nesting_level,
                           ocs::OutputBuffer &out, const char *entry_name) {
   DENTER(TOM_LAYER);
   char indent[128];
   int i;
   bool is_XML_elem = false;
   dstring attr = DSTRING_INIT;
   bool is_attr = false;


   if (!lp) {
      DRETURN_VOID;
   }

   {
      int max = nesting_level * 2;
      // one byte stays for the terminating NUL
      if (max > 127)
      max = 127;
      for (i = 0; i < max; i++)
         indent[i] = ' ';
      indent[i] = '\0';
   }

   // the list holds elements of any type; one holding the attribute list of an XML element is written as such
   for (const auto ep : lp) {
      is_XML_elem = false;
      is_attr = false;

      ocs::tom::ConstElement<ocs::tom::XMLE> xml_elem;
      if (ocs::tom::has<XMLE_Attribute>(ep.raw())) {
         xml_elem = ocs::tom::ConstElement<ocs::tom::XMLE>(ep.raw());
         sge_dstring_clear(&attr);
         is_attr = lAttributesToString_(xml_elem.get<XMLE_Attribute>(), &attr);
         is_XML_elem = true;
      }
      
      if (is_XML_elem && (xml_elem.get<XMLE_Print>()))  {
         // an element to be printed holds the name and the value of its tag
         const ocs::tom::ConstElement<ocs::tom::XMLA> elem = xml_elem.get_as<XMLE_Element, ocs::tom::XMLA>();
         if (elem.get<XMLA_Value>() != nullptr){
            out.append(indent).append('<').append(elem.get<XMLA_Name>())
               .append(is_attr ? sge_dstring_get_string(&attr) : "").append('>');
            out.append(elem.get<XMLA_Value>());
            lWriteListXML_(xml_elem.get<XMLE_List>(), nesting_level + 1, out);
            out.append("</").append(elem.get<XMLA_Name>()).append(">\n");
         } else {
            out.append(indent).append('<').append(elem.get<XMLA_Name>())
               .append(is_attr ? sge_dstring_get_string(&attr) : "").append(">\n");
            lWriteListXML_(xml_elem.get<XMLE_List>(), nesting_level + 1, out);
            out.append(indent).append("</").append(elem.get<XMLA_Name>()).append(">\n");
         }
      }
      else {
         // a list without a name ("No list name specified"), or with one that is no XML name
         // (empty or with blanks, e.g. "job ids"), is written as element
         const char* listName = entry_name != nullptr ? entry_name : ocs::tom::list_name(lp);
         if (!xml_is_element_name(listName)) {
            listName = "element";
         }
         out.append(indent).append('<').append(listName).append(is_attr ? sge_dstring_get_string(&attr) : "")
            .append(">\n");
         lWriteElemXML_(ep, nesting_level + 1, out);
         out.append(indent).append("</").append(listName).append(">\n");
      }
   }
   sge_dstring_free(&attr);
   DRETURN_VOID;
}

/**
 * @brief Append an element in XML format to an output buffer
 *
 * @param ep the element, of any type; an empty handle writes nothing
 * @param[out] out buffer to append to
 * @return none
 *
 * @note MT-NOTE: is thread safe, works only on the objects which are passed in
 */
void lWriteElemXMLTo(const ocs::tom::ConstRawElement ep, ocs::OutputBuffer &out) {
   DENTER(TOM_LAYER);
   lWriteElemXML_(ep, 0, out);
   DRETURN_VOID;
}

/**
 * @brief Write an element in XML format to a stream
 *
 * The document is rendered into a buffer first and written with one insertion.
 *
 * @param ep the element, of any type; an empty handle writes nothing
 * @param[out] os stream to write to
 * @return none
 *
 * @note MT-NOTE: is thread safe, works only on the objects which are passed in
 */
void lWriteElemXMLTo(const ocs::tom::ConstRawElement ep, std::ostream &os) {
   DENTER(TOM_LAYER);
   ocs::OutputBuffer out;
   lWriteElemXML_(ep, 0, out);
   os << out.view();
   DRETURN_VOID;
}
/**
 * @brief Write an element to a file stream in XML format
 *
 * @param ep the element, of any type; an empty handle writes nothing
 * @param[out] fp file stream to write to
 *
 * @note MT-NOTE: is thread safe, works only on the objects which are passed in
 */
void lWriteElemXMLTo(const ocs::tom::ConstRawElement ep, FILE *fp) {
   DENTER(TOM_LAYER);
   ocs::OutputBuffer out;
   lWriteElemXML_(ep, 0, out);
   const std::string_view text = out.view();
   if (!text.empty()) {
      fwrite(text.data(), 1, text.size(), fp);
   }
   DRETURN_VOID;
}

/**
 * @brief Write the value of one field of an element that is no XML head or XML element
 *
 * Switches on the field's type from the element's descriptor, so every read
 * matches the field and none throws.
 *
 * @param ep the element, which holds @p nm
 * @param nm the field
 * @param type the field's type in the element's descriptor
 * @param attr_name the field's name, the tag the value is written in
 * @param nesting_level indentation depth of the element
 * @param space the indentation of the element's fields, @p nesting_level times two blanks
 * @param out the buffer to append to
 * @return nothing
 */
static void ocs_xml_write_field_value(const ocs::tom::ConstRawElement ep, const int nm,
                                      const ocs::tom::FieldType type, const char *attr_name,
                                      const int nesting_level, const char *space, ocs::OutputBuffer &out) {
   switch (type) {
      case ocs::tom::FieldType::Int32:
         out.format("{}", ep.get<std::int32_t>(nm));
         break;
      case ocs::tom::FieldType::Uint32:
         out.format("{}", ep.get<std::uint32_t>(nm));
         break;
      case ocs::tom::FieldType::Uint64: {
         const auto value = ep.get<std::uint64_t>(nm);

         // hack: assume it is a timestamp when the attribute name contains "time"
         if (strstr(attr_name, "time") != nullptr) {
            static bool compat = sge_getenv("SGE_QSTAT_SGE_COMPATIBILITY") != nullptr;
            if (compat) {
               out.format("{}", value / 1000000);
            } else {
               if (value == 0) {
                  out.append('0');
               } else {
                  // called per timestamp of every object written, format on the stack
                  char time_buf[128];
                  ocs_ctime64_to(time_buf, sizeof(time_buf), value, true);
                  out.append(time_buf);
               }
            }
         } else {
            out.format("{}", value);
         }
      } break;
      case ocs::tom::FieldType::String: {
         dstring string = DSTRING_INIT;
         if (escape_string(ep.get<const char *>(nm), &string)) {
            out.append(sge_dstring_get_string(&string));
            sge_dstring_free(&string);
         }
      } break;
      case ocs::tom::FieldType::Host: {
         dstring string = DSTRING_INIT;
         if (escape_string(ep.get<ocs::tom::Host>(nm).c_str(), &string)) {
            out.append(sge_dstring_get_string(&string));
            sge_dstring_free(&string);
         }
      } break;
      case ocs::tom::FieldType::List:
         if (const auto tlp = ep.get<ocs::tom::ConstRawList>(nm)) {
            out.append('\n');
            lWriteListXML_(tlp, nesting_level + 1, out, xml_list_entry_name(nm));
            out.append(space);
         }
         break;
      case ocs::tom::FieldType::Object:
         if (const auto tep = ep.get<ocs::tom::ConstRawElement>(nm)) {
            out.append('\n');
            lWriteElemXML_(tep, nesting_level, out);
            out.append(space);
         }
         break;
      case ocs::tom::FieldType::Double:
         // what operator<< printed: six significant digits, %g style
         out.format("{:g}", ep.get<double>(nm));
         break;
      case ocs::tom::FieldType::Int64:
         out.format("{}", ep.get<std::int64_t>(nm));
         break;
      case ocs::tom::FieldType::Bool:
         out.append(ep.get<bool>(nm) ? "true" : "false");
         break;
      case ocs::tom::FieldType::Ref:
         /* cannot be printed */
         break;
   }
}

/**
 * @brief Write an element as XML
 *
 * An XML head element is written as the document head, an XML element through
 * its attributes, name and value, any other element field by field over the
 * fields that have a value. Empty lists, unset strings and references are left
 * out. The field walk is generic: it goes over the fields the element's
 * descriptor holds, in their order, with each field's type from the
 * descriptor and its name from the object model.
 *
 * @param ep the element, of any type; an empty handle writes nothing
 * @param nesting_level indentation depth
 * @param out the buffer to append to
 */
static void lWriteElemXML_(const ocs::tom::ConstRawElement ep, const int nesting_level, ocs::OutputBuffer &out) {
   DENTER(TOM_LAYER);

   int i;
   char space[128];
   int max = nesting_level *2;

   if (!ep) {
      DRETURN_VOID;
   }

   // one byte stays for the terminating NUL
   if (max > 127) {
      max = 127;
   }

   for (i = 0; i < max; i++) {
      space[i] = ' ';
   }
   space[i] = '\0';

   // ep is of any type; an element holding the fields of an XML head or element is written as such
   if (ocs::tom::has<XMLH_Version>(ep.raw())) {
      lWriteXMLHead_(ocs::tom::ConstElement<ocs::tom::XMLH>(ep.raw()), nesting_level, out);
   } else if (ocs::tom::has<XMLE_Attribute>(ep.raw())) {
      const ocs::tom::ConstElement<ocs::tom::XMLE> xml_elem(ep.raw());
      if (xml_elem.get<XMLE_Print>()) {
         dstring attr = DSTRING_INIT;
         // an element to be printed holds the name and the value of its tag
         const ocs::tom::ConstElement<ocs::tom::XMLA> elem = xml_elem.get_as<XMLE_Element, ocs::tom::XMLA>();
         const bool is_attr = lAttributesToString_(xml_elem.get<XMLE_Attribute>(), &attr);

         out.append(space).append('<').append(elem.get<XMLA_Name>())
            .append(is_attr ? sge_dstring_get_string(&attr) : "").append('>');
         out.append(elem.get<XMLA_Value>());
         lWriteListXML_(xml_elem.get<XMLE_List>(), nesting_level + 1, out);
         out.append("</").append(elem.get<XMLA_Name>()).append(">\n");

         sge_dstring_free(&attr);
      } else{
         lWriteElemXML_(xml_elem.get<XMLE_Element>(), nesting_level, out);
         lWriteListXML_(xml_elem.get<XMLE_List>(), nesting_level, out);
      }
   } else {
      const ocs::tom::FieldDescr *descr = ep.descr();
      for (const auto f : ocs::tom::present_fields(descr)) {
         const int nm = descr[f.pos].nm;
         const ocs::tom::FieldType type = ocs::tom::field_type_of(descr[f.pos].mt);

         // empty lists, unset strings and references are left out
         if ((type == ocs::tom::FieldType::List && ep.get<ocs::tom::ConstRawList>(nm).empty()) ||
             (type == ocs::tom::FieldType::String && ep.get<const char *>(nm) == nullptr) ||
             type == ocs::tom::FieldType::Ref) {
            continue;
         }

         // a name of the model is a constant, so it outlives the nested writes below
         const char *attr_name = ocs::tom::field_name(nm);
         out.append(space).append('<').append(attr_name).append('>');
         ocs_xml_write_field_value(ep, nm, type, attr_name, nesting_level, space, out);
         out.append("</").append(attr_name).append(">\n");
      }
   }
   DRETURN_VOID;
}

/**
 * @brief Append an attribute holding a double, rendered with five decimal places
 *
 * @param[in,out] attributeList the attribute list to append to
 * @param name the attribute name
 * @param value the value
 * @return the new attribute element
 */
ocs::tom::Element<ocs::tom::XMLE> xml_append_Attr_D(const ocs::tom::List<ocs::tom::XMLE> attributeList,
                                                    const char *name, const double value) {
   DENTER(TOM_LAYER);
   char buffer[20];
   snprintf(buffer, sizeof(buffer), "%.5f", value);
   DRETURN(append_Attr_S(attributeList, name, buffer));
}

/**
 * @brief Append an attribute holding a double, rendered in at most eight characters - fixed point below
 *        99999999, otherwise three significant digits
 *
 * @param[in,out] attributeList the attribute list to append to
 * @param name the attribute name
 * @param value the value
 * @return the new attribute element
 */
ocs::tom::Element<ocs::tom::XMLE> xml_append_Attr_D8(const ocs::tom::List<ocs::tom::XMLE> attributeList,
                                                     const char *name, const double value) {
   DENTER(TOM_LAYER);
   char buffer[20];
   if (value > 99999999)
      snprintf(buffer, sizeof(buffer), "%.3g", value);
   else
      snprintf(buffer, sizeof(buffer), "%.0f", value);
   DRETURN(append_Attr_S(attributeList, name, buffer));
}

/**
 * @brief Append an attribute holding a string, XML escaped
 *
 * @param[in,out] attributeList the attribute list to append to
 * @param name the attribute name
 * @param value the value
 * @return the new attribute element
 */
ocs::tom::Element<ocs::tom::XMLE> xml_append_Attr_S(const ocs::tom::List<ocs::tom::XMLE> attributeList,
                                                    const char *name, const char *value) {
   DENTER(TOM_LAYER);
   dstring string = DSTRING_INIT;
   ocs::tom::Element<ocs::tom::XMLE> xml_Elem;
   
   if (escape_string(value, &string)) {
      xml_Elem = append_Attr_S(attributeList, name, sge_dstring_get_string(&string));
      sge_dstring_free(&string);
   } else {
      xml_Elem = append_Attr_S(attributeList, name, "");
   }

   DRETURN(xml_Elem);
}

/**
 * @brief Append an attribute holding an int
 *
 * @param[in,out] attributeList the attribute list to append to
 * @param name the attribute name
 * @param value the value
 * @return the new attribute element
 */
ocs::tom::Element<ocs::tom::XMLE> xml_append_Attr_I(const ocs::tom::List<ocs::tom::XMLE> attributeList,
                                                    const char *name, const int value) {
   DENTER(TOM_LAYER);
   char buffer[20];
   snprintf(buffer, sizeof(buffer), "%d", value);
   DRETURN(append_Attr_S(attributeList, name, buffer));
}

/**
 * @brief Append an attribute holding an unsigned integer
 *
 * @param[in,out] attributeList the attribute list to append to
 * @param name the attribute name
 * @param value the value
 * @return the new attribute element
 */
ocs::tom::Element<ocs::tom::XMLE> xml_append_Attr_U(const ocs::tom::List<ocs::tom::XMLE> attributeList,
                                                    const char *name, const uint32_t value) {
   DENTER(TOM_LAYER);
   char buffer[20];
   snprintf(buffer, sizeof(buffer), sge_u32, value);
   DRETURN(append_Attr_S(attributeList, name, buffer));
}

/**
 * @brief Render an attribute list as the attributes of an XML tag
 *
 * @param attr_list the attributes; may be an empty handle
 * @param[out] attr receives ` name="value"` per attribute, appended
 * @return true when there was an attribute to render, false for none or a missing @p attr
 */
static bool lAttributesToString_(const ocs::tom::ConstList<ocs::tom::XMLA> attr_list, dstring *attr) {
   DENTER(TOM_LAYER);
   if (attr == nullptr) {
      DRETURN(false);
   }

   if (attr_list.empty()) {
      DRETURN(false);
   }
   for (const auto attr_elem : attr_list) {
      const char *name = attr_elem.get<XMLA_Name>();
      const char *value = attr_elem.get<XMLA_Value>();

      sge_dstring_sprintf_append(attr, " %s=\"%s\"", name, value);
   }
   DRETURN(true);
}

/**
 * @brief Write an XML document head, its stylesheets and the elements nested in it
 *
 * @param ep the document head; an empty handle writes nothing
 * @param nesting_level indentation depth of the nested elements, less one
 * @param out the buffer to append to
 */
static void lWriteXMLHead_(const ocs::tom::ConstElement<ocs::tom::XMLH> ep, const int nesting_level,
                           ocs::OutputBuffer &out) {
   DENTER(TOM_LAYER);

   if (!ep){
      DRETURN_VOID;
   }

   dstring attr = DSTRING_INIT;
   const bool is_attr = lAttributesToString_(ep.get<XMLH_Attribute>(), &attr);

   out.append(ep.get<XMLH_Version>()).append('\n');

   for (const auto elem : ep.get<XMLH_Stylesheet>()) {
      out.append("<xsl:stylesheet ").append(elem.get<XMLS_Name>()).append("=\"").append(elem.get<XMLS_Value>())
         .append("\" version=\"").append(elem.get<XMLS_Version>()).append("\">\n");
   }

   const char *name = ep.get<XMLH_Name>();
   out.append('<').append(name).append(' ').append(is_attr ? sge_dstring_get_string(&attr) : "").append(">\n");
   lWriteListXML_(ep.get<XMLH_Element>(), nesting_level +1, out);
   out.append("</").append(name).append(">\n");

   sge_dstring_free(&attr);
   DRETURN_VOID;
}

/**
 * @brief Append an XML element to be printed, holding a tag name and its value
 *
 * @param[in,out] attributeList the list to append to; an empty handle appends nothing
 * @param name the tag name
 * @param value the value, already escaped; nullptr appends nothing
 * @return the new element, or an empty handle when nothing was appended
 */
static ocs::tom::Element<ocs::tom::XMLE> append_Attr_S(const ocs::tom::List<ocs::tom::XMLE> attributeList,
                                                       const char *name, const char *value) {
   DENTER(TOM_LAYER);
   if (value == nullptr || !attributeList) {
      DRETURN(nullptr);
   }
   auto elem = ocs::tom::ElementPtr<ocs::tom::XMLA>::create();
   elem->set<XMLA_Name>(name);
   elem->set<XMLA_Value>(value);

   auto parent = ocs::tom::ElementPtr<ocs::tom::XMLE>::create();
   parent->set<XMLE_Element>(std::move(elem));
   parent->set<XMLE_Print>(true);
   DRETURN(attributeList.push_back(std::move(parent)));
}

/**
 * @brief Replace the characters XML reserves with their entities
 *
 * Bytes XML does not allow are replaced as well, see ocs::xml_escape_to() (CS-3416).
 *
 * @param string the text to escape; nullptr yields false
 * @param[out] target receives the escaped text
 * @return true when something was written
 */
bool escape_string(const char *string, dstring *target){
   DENTER(TOM_LAYER);

   if (target == nullptr) {
      DPRINTF("no target string in excape_string()\n");
      ocs::TerminationManager::trigger_abort();
   }

   if (string == nullptr){
      DRETURN(false);
   }

   std::string escaped;
   ocs::xml_escape_to(string, escaped);
   sge_dstring_append(target, escaped.c_str());
   DRETURN(true);
}

