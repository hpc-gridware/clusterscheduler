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

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "uti/sge_dstring.h"
#include "uti/sge_log.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_time.h"
#include "uti/ocs_TerminationManager.h"

#include "cull/cull_lerrnoP.h"
#include "cull/cull_list.h"
#include "cull/msg_cull.h"

#include "sgeobj/sge_cull_xml.h"

static void lWriteElemXML_(const lListElem *ep, int nesting_level, FILE *fp, int ignore_cull_name);
static void lWriteListXML_(const lList *lp, int nesting_level, FILE *fp, int ignore_cull_name); 
static bool lAttributesToString_(const lList *attr_list, dstring *attr);
static void lWriteXMLHead_(const lListElem *ep, int nesting_level, FILE *fp, int ignore_cull_name);
static lListElem *append_Attr_S(lList *attributeList, const char *name, const char *value);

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
   DENTER(CULL_LAYER);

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

lListElem* xml_getHead(const char *name, lList *list, lList *attributes) {
   lListElem *xml_head = nullptr;

   xml_head = lCreateElem(XMLH_Type);

   if (xml_head) {
      
      lSetString(xml_head, XMLH_Version, "<?xml version='1.0'?>");
      lSetString(xml_head, XMLH_Name, name);
      lSetList(xml_head, XMLH_Attribute, attributes);
      lSetList(xml_head, XMLH_Element, list);
      xml_addAttribute(xml_head, "xmlns:xsd", "https://github.com/hpc-gridware/clusterscheduler/raw/master/source/dist/util/resources/schemas/qstat/qstat.xsd");

/* we do not support stylesheets yet */
/*    xml_addStylesheet(xml_head, "xmlns:xsl", "http://www.w3.org/1999/XSL/Transform", "1.0");*/
   }
   
   return xml_head;
}

void xml_addStylesheet(lListElem *xml_head, const char* name, const char *url, const char *version) {
   lListElem *stylesheet_elem = lCreateElem(XMLS_Type);
   lList *stylesheet_list = nullptr;
   
   if (stylesheet_elem) {
      lSetString(stylesheet_elem, XMLS_Name, name);
      lSetString(stylesheet_elem, XMLS_Value, url);
      lSetString(stylesheet_elem, XMLS_Version, version);
      stylesheet_list = lGetListRW(xml_head, XMLH_Stylesheet);
      if (!stylesheet_list) {
         lSetList(xml_head, XMLH_Stylesheet, (stylesheet_list = lCreateList("Stylesheet", XMLS_Type)));
      }
      
      lAppendElem(stylesheet_list, stylesheet_elem);
   }   
}

void xml_addAttributeD(lListElem *xml_elem, const char *name, double value){
   DSTRING_STATIC(string, 512);
   xml_addAttribute(xml_elem, name, sge_dstring_sprintf(&string, "%f", value));
}

void xml_addAttribute(lListElem *xml_elem, const char *name, const char *value){
   lListElem *attr_elem = lCreateElem(XMLA_Type);
   lList *attr_list = nullptr;
   dstring mod_value = DSTRING_INIT;
   bool is_mod_value; 
   DENTER(CULL_LAYER);

   is_mod_value = escape_string(value, &mod_value); 
   
   if (attr_elem) {
      lSetString(attr_elem, XMLA_Name, name);
      lSetString(attr_elem, XMLA_Value, (is_mod_value?sge_dstring_get_string(&mod_value):""));
      if (lGetPosViaElem(xml_elem, XMLH_Attribute, SGE_NO_ABORT) != -1) {   
         attr_list = lGetListRW(xml_elem, XMLH_Attribute);
         if (!attr_list)
            lSetList(xml_elem, XMLH_Attribute, (attr_list = lCreateList("Attributes", XMLA_Type)));
      }
      else if (lGetPosViaElem(xml_elem, XMLE_Attribute, SGE_NO_ABORT) != -1) {
         attr_list = lGetListRW(xml_elem, XMLE_Attribute);
         if (!attr_list)
            lSetList(xml_elem, XMLE_Attribute, (attr_list = lCreateList("Attributes", XMLA_Type)));
      }
      else {
         sge_dstring_free(&mod_value);
         CRITICAL("xml_addAttribute() called on wrong cull structure");
         ocs::TerminationManager::trigger_abort();
      }
      lAppendElem(attr_list, attr_elem);
   }
   sge_dstring_free(&mod_value);
   DRETURN_VOID;
}

/****** cull/list/lWriteListXMLTo() **********************************************
*  NAME
*     lWriteListXMLTo() -- Write a list to a file stream 
*
*  SYNOPSIS
*     void lWriteListXMLTo(const lList *lp, FILE *fp) 
*
*  FUNCTION
*     Write a list to a file stream in XML format
*
*  INPUTS
*     const lList *lp   - list 
*     int nesting_level - current nesting level
*     FILE *fp          - file stream 
*
*  NOTE:
*    MT-NOTE: is thread save, works only on the objects which are passed in 
*
*******************************************************************************/
static void lWriteListXML_(const lList *lp, int nesting_level, FILE *fp, int ignore_cull_name) 
{
   const lListElem *ep;
   char indent[128];
   int i;
   bool is_XML_elem = false;
   dstring attr = DSTRING_INIT;
   bool is_attr = false;

   DENTER(CULL_LAYER);
   
   if (!lp) {
      LERROR(LELISTNULL);
      DRETURN_VOID;
   }

   {
      int max = nesting_level * 2;
      if (max > 128)
      max = 128;
      for (i = 0; i < max; i++)
         indent[i] = ' ';
      indent[i] = '\0';
   }

   for_each_ep(ep, lp) {
      is_XML_elem = false;
      is_attr = false;

      if (lGetPosViaElem(ep, XMLE_Attribute, SGE_NO_ABORT) != -1) {
         sge_dstring_clear(&attr);
         is_attr = lAttributesToString_(lGetList(ep, XMLE_Attribute), &attr);  
         is_XML_elem = true;
      }
      
      if (is_XML_elem && (lGetBool(ep, XMLE_Print)))  {
         lListElem *elem = lGetObject(ep, XMLE_Element);
         if (!fp){
            if (lGetString(elem, XMLA_Value) != nullptr){
               DPRINTF("%s<%s%s>", indent, lGetString(elem, XMLA_Name), (is_attr?sge_dstring_get_string(&attr):""));
               DPRINTF("%s", lGetString(elem, XMLA_Value));
               lWriteListXML_(lGetList(ep, XMLE_List), nesting_level+1, fp, ignore_cull_name);
               DPRINTF("</%s>\n", lGetString(elem, XMLA_Name));
            }
            else{
               DPRINTF("%s<%s%s>\n", indent, lGetString(elem, XMLA_Name), (is_attr?sge_dstring_get_string(&attr):""));
               lWriteListXML_(lGetList(ep, XMLE_List), nesting_level+1, fp, ignore_cull_name);
               DPRINTF("%s</%s>\n", indent,lGetString(elem, XMLA_Name));
            }
         }
         else {
            if (lGetString(elem, XMLA_Value) != nullptr){
               fprintf(fp, "%s<%s%s>", indent, lGetString(elem, XMLA_Name), (is_attr?sge_dstring_get_string(&attr):""));
               fprintf(fp, "%s", lGetString(elem, XMLA_Value));
               lWriteListXML_(lGetList(ep, XMLE_List), nesting_level+1, fp, ignore_cull_name);
               fprintf(fp, "</%s>\n", lGetString(elem, XMLA_Name));
            }
            else{
               fprintf(fp, "%s<%s%s>\n", indent, lGetString(elem, XMLA_Name), (is_attr?sge_dstring_get_string(&attr):""));
               lWriteListXML_(lGetList(ep, XMLE_List), nesting_level+1, fp, ignore_cull_name);
               fprintf(fp, "%s</%s>\n", indent, lGetString(elem, XMLA_Name));
            }
         }
      }
      else {
         // a list without a name ("No list name specified"), or with one that is no XML name
         // (empty or with blanks, e.g. "job ids"), is written as element
         const char* listName = lGetListName(lp);
         if (!xml_is_element_name(listName)) {
            listName = "element";
         }
         if (!fp){
            DPRINTF("%s<%s%s>\n", indent, listName, ((is_attr)?sge_dstring_get_string(&attr):""));
            
            lWriteElemXML_(ep, nesting_level+1, nullptr, ignore_cull_name);
            
            DPRINTF("%s</%s>\n", indent, listName);
         }
         else {
            fprintf(fp, "%s<%s%s>\n", indent, listName, ((is_attr)?sge_dstring_get_string(&attr):""));
            
            lWriteElemXML_(ep, nesting_level+1, fp, ignore_cull_name);
            fprintf(fp, "%s</%s>\n", indent, listName);
         }
      }
   }
   sge_dstring_free(&attr);
   DRETURN_VOID;
}


/****** cull/list/lWriteElemXML() ************************************************
*  NAME
*     lWriteElemXML() -- Write a element to monitoring level CULL_LAYER 
*
*  SYNOPSIS
*     void lWriteElemXML(const lListElem *ep) 
*
*  FUNCTION
*     Write a element to monitoring level CULL_LAYER a info message 
*
*  INPUTS
*     const lListElem *ep - element 
******************************************************************************/
void lWriteElemXML(const lListElem *ep) 
{
   DENTER(CULL_LAYER);

   lWriteElemXML_(ep, 0, nullptr, -1);

   DRETURN_VOID;
}

/****** cull/list/lWriteElemXMLTo() **********************************************
*  NAME
*     lWriteElemXMLTo() -- Write a element to file stream 
*
*  SYNOPSIS
*     void lWriteElemXMLTo(const lListElem *ep, FILE *fp) 
*
*  FUNCTION
*     Write a element to file stream in XML format 
*
*  INPUTS
*     const lListElem *ep  - element 
*     FILE *fp             - file stream 
*     int ignore_cull_name - ignore the specified cull name if != -1 
*   
*  NOTE:
*    MT-NOTE: is thread save, works only on the objects which are passed in 
******************************************************************************/
void lWriteElemXMLTo(const lListElem *ep, FILE *fp, int ignore_cull_name) 
{
   DENTER(CULL_LAYER);

   lWriteElemXML_(ep, 0, fp, ignore_cull_name);

   DRETURN_VOID;
}

static void lWriteElemXML_(const lListElem *ep, int nesting_level, FILE *fp, int ignore_cull_name) 
{
   int i;
   char space[128];
   lList *tlp;
   lListElem *tep;
   const char *str;
   const char *attr_name;
   int max = nesting_level *2;

   DENTER(CULL_LAYER);

   if (!ep) {
      LERROR(LEELEMNULL);
      DRETURN_VOID;
   }

   if (max > 128) {
      max = 128;
   }

   for (i = 0; i < max; i++) {
      space[i] = ' ';
   }
   space[i] = '\0';

   if (lGetPosViaElem(ep, XMLH_Version, SGE_NO_ABORT) != -1) {   
      lWriteXMLHead_(ep, nesting_level, fp, ignore_cull_name);        
   } else if (lGetPosViaElem(ep, XMLE_Attribute, SGE_NO_ABORT) !=-1 ) {
      if (lGetBool(ep, XMLE_Print)) {
         dstring attr = DSTRING_INIT;
         bool is_attr; 
         lListElem *elem = lGetObject(ep, XMLE_Element);
         is_attr = lAttributesToString_(lGetList(ep, XMLE_Attribute), &attr); 
         if (!fp){
            DPRINTF("%s<%s%s>", space, lGetString(elem, XMLA_Name), (is_attr?sge_dstring_get_string(&attr):""));
            DPRINTF("%s", lGetString(elem, XMLA_Value));
            lWriteListXML_(lGetList(ep, XMLE_List), nesting_level+1, fp, ignore_cull_name);
            DPRINTF("</%s>\n", lGetString(elem, XMLA_Name));
         }
         else {
            fprintf(fp, "%s<%s%s>", space, lGetString(elem, XMLA_Name), (is_attr?sge_dstring_get_string(&attr):""));
            fprintf(fp, "%s", lGetString(elem, XMLA_Value));
            lWriteListXML_(lGetList(ep, XMLE_List), nesting_level+1, fp, ignore_cull_name);
            fprintf(fp, "</%s>\n", lGetString(elem, XMLA_Name));
         }
         sge_dstring_free(&attr);
      }
      else{
         lWriteElemXML_(lGetObject(ep, XMLE_Element), nesting_level, fp, ignore_cull_name);
         lWriteListXML_(lGetList(ep, XMLE_List), nesting_level, fp, ignore_cull_name);
      }
   } else {  
      for (i = 0; mt_get_type(ep->descr[i].mt) != lEndT; i++) {
         if (ep->descr[i].nm != ignore_cull_name || ignore_cull_name == -1) { 
            /* ignore empty lists */
            switch (mt_get_type(ep->descr[i].mt)) {
            case lListT :
               tlp = lGetPosList(ep, i);
               if (lGetNumberOfElem(tlp) == 0)
                  continue;
               break;   
            case lStringT:
               if (lGetPosString(ep, i) == nullptr)
                  continue;
               break;
            case lRefT:
               /* connot print a ref */
               continue;
            }   
            
            attr_name = lNm2Str(ep->descr[i].nm);
            if (!fp) {
               DPRINTF("%s<%s>", space, attr_name);
            }
            else {
               fprintf(fp, "%s<%s>", space, attr_name);
            }
            switch (mt_get_type(ep->descr[i].mt)) {
            case lIntT:
               if (!fp) {
                  DPRINTF("%d", lGetPosInt(ep, i));
               } else {
                  fprintf(fp, "%d", lGetPosInt(ep, i));
               }
               break;
               case lUlongT:
                  if (!fp) {
                     DPRINTF( sge_u32, lGetPosUlong(ep, i));
                  } else {
                     fprintf(fp, sge_u32, lGetPosUlong(ep, i));
                  }
                  break;
            case lUlong64T:
            {
               u_long64 value = lGetPosUlong64(ep, i);

               // hack: assume it is a timestamp when the attribute name contains "time"
               if (strstr(attr_name, "time") != nullptr) {
                  static bool compat = sge_getenv("SGE_QSTAT_SGE_COMPATIBILITY") != nullptr;
                  if (compat) {
                     if (!fp) {
                        DPRINTF(sge_u64, value / 1000000);
                     } else {
                        fprintf(fp, sge_u64, value / 1000000);
                     }
                  } else {
                     if (value == 0) {
                        if (!fp) {
                           DPRINTF("0");
                        } else {
                           fprintf(fp, "0");
                        }
                     } else {
                        DSTRING_STATIC(dstr, 128);
                        if (!fp) {
                           DPRINTF("%s", sge_ctime64_xml(value, &dstr));
                        } else {
                           fprintf(fp, "%s", sge_ctime64_xml(value, &dstr));
                        }
                     }
                  }
               } else {
                  if (!fp) {
                     DPRINTF(sge_u64, value);
                  } else {
                     fprintf(fp, sge_u64, value);
                  }
               }
            }
               break;
            case lStringT:
               {
                  dstring string = DSTRING_INIT;
                  str = lGetPosString(ep, i);
                  if (escape_string(str, &string)) {
                     if (!fp) {
                        DPRINTF("%s", sge_dstring_get_string(&string) );
                     } else {
                        fprintf(fp, "%s", sge_dstring_get_string(&string) );
                     }
                     
                     sge_dstring_free(&string);
                  }
               }
               break;

            case lHostT:
               {
                  dstring string = DSTRING_INIT;
                  str = lGetPosHost(ep, i);
                  if (escape_string(str, &string)) {
                     if (!fp) {
                        DPRINTF("%s", sge_dstring_get_string(&string) );
                     } else {
                        fprintf(fp, "%s", sge_dstring_get_string(&string) );
                     }
                     sge_dstring_free(&string);
                  }
               }
               break;

            case lListT:
               tlp = lGetPosList(ep, i);
               if (tlp) {
                  if (!fp) {
                     DPRINTF("\n");
                  }   
                  else {
                     fprintf(fp, "\n");
                  }
                  lWriteListXML_(tlp, nesting_level + 1, fp, ignore_cull_name);

                  if (!fp){ 
                     DPRINTF("%s", space);
                  }
                  else { 
                     fprintf(fp, "%s", space);
                  }
               }
               break;

            case lObjectT:
               tep = lGetPosObject(ep, i);
               if (tep) {
                  if (!fp) {
                     DPRINTF("\n");
                  }
                  else {
                     fprintf(fp, "\n");
                  }
                  lWriteElemXML_(tep, nesting_level, fp, ignore_cull_name);
                  if (!fp) {
                     DPRINTF("%s", space);
                  }
                  else { 
                     fprintf(fp, "%s", space);
                  }
               }
               break;
            case lFloatT:
               if (!fp) {
                  DPRINTF("%f", lGetPosFloat(ep, i));
               } else {
                  fprintf(fp, "%f", lGetPosFloat(ep, i));
               }
               break;
            case lDoubleT:
               if (!fp) {
                  DPRINTF("%f", lGetPosDouble(ep, i));
               } else {
                  fprintf(fp, "%f", lGetPosDouble(ep, i));
               }
               break;
            case lLongT:
               if (!fp) {
                  DPRINTF("%ld", lGetPosLong(ep, i));
               } else {
                  fprintf(fp, "%ld", lGetPosLong(ep, i));
               }
               break;
            case lBoolT:
               if (!fp) {
                  DPRINTF("%s", lGetPosBool(ep, i) ? "true" : "false");
               } else {
                  fprintf(fp, "%s", lGetPosBool(ep, i) ? "true" : "false");
               }
               break;
            case lCharT:
               if (!fp) {
                  DPRINTF("%c", lGetPosChar(ep, i));
               } else {
                  fprintf(fp, "%c", lGetPosChar(ep, i));
               }
               break;
            case lRefT:
               /* cannot be printed */
               break;
            default:
               unknownType("lWriteElem");
            }
            if (!fp) {
               DPRINTF("</%s>\n", space, attr_name);
            }
            else {
               fprintf(fp, "</%s>\n", attr_name);
            }
         }
      }
   }
   DRETURN_VOID;
}

lListElem *xml_append_Attr_D(lList *attributeList, const char *name, double value) {
   char buffer[20];
   snprintf(buffer, sizeof(buffer), "%.5f", value);
   return append_Attr_S(attributeList, name, buffer);
}

lListElem *xml_append_Attr_D8(lList *attributeList, const char *name, double value) {
   char buffer[20];
   if (value > 99999999)
      snprintf(buffer, sizeof(buffer), "%.3g", value);
   else
      snprintf(buffer, sizeof(buffer), "%.0f", value);
   return append_Attr_S(attributeList, name, buffer);
}

lListElem *xml_append_Attr_S(lList *attributeList, const char *name, const char *value){
   dstring string = DSTRING_INIT;
   lListElem *xml_Elem = nullptr;
   
   if (escape_string(value, &string)) {
      xml_Elem = append_Attr_S(attributeList, name, sge_dstring_get_string(&string));
      sge_dstring_free(&string);
   }
   else
      xml_Elem = append_Attr_S(attributeList, name, "");
         
   return xml_Elem;         
}

lListElem *xml_append_Attr_I(lList *attributeList, const char *name, int value) {
   char buffer[20];
   snprintf(buffer, sizeof(buffer), "%d", value);
   return append_Attr_S(attributeList, name, buffer);
}

lListElem *xml_append_Attr_U(lList *attributeList, const char *name, u_long32 value) {
   char buffer[20];
   snprintf(buffer, sizeof(buffer), sge_u32, value);
   return append_Attr_S(attributeList, name, buffer);
}

static bool lAttributesToString_(const lList *attr_list, dstring *attr){
   const lListElem *attr_elem = nullptr;
   
   if(attr == nullptr)
      return false;

   if (lGetNumberOfElem(attr_list) == 0){
      return false;
   }
   else {
      for_each_ep(attr_elem, attr_list) {
         const char *name = lGetString(attr_elem, XMLA_Name);
         const char *value = lGetString(attr_elem, XMLA_Value);

         sge_dstring_sprintf_append(attr, " %s=\"%s\"", name, value);
      }
   }
   return true;
}

static void lWriteXMLHead_(const lListElem *ep, int nesting_level, FILE *fp, int ignore_cull_name) {
   const lListElem *elem = nullptr;
   const char *name = nullptr;
   dstring attr = DSTRING_INIT;
   bool is_attr = false;
   
   DENTER(CULL_LAYER);
   
   if (!ep){
      DRETURN_VOID;
   }

   name = lGetString(ep, XMLH_Name);
   is_attr = lAttributesToString_(lGetList(ep, XMLH_Attribute), &attr);

   if (!fp) {
      DPRINTF("%s\n", lGetString(ep, XMLH_Version));
      
      for_each_ep(elem, lGetList(ep, XMLH_Stylesheet)) {
         DPRINTF("<xsl:stylesheet %s=\"%s\" version=\"%s\">\n", lGetString(elem, XMLS_Name),
                 lGetString(elem, XMLS_Value), lGetString(elem, XMLS_Version));
      }
      DPRINTF("<%s %s>\n", name, (is_attr?sge_dstring_get_string(&attr):""));
      lWriteListXML_(lGetList(ep, XMLH_Element), nesting_level +1, fp, ignore_cull_name); 
      DPRINTF("</%s>\n", name);
   }
   else {
      fprintf(fp, "%s\n", lGetString(ep, XMLH_Version));
      for_each_ep(elem, lGetList(ep, XMLH_Stylesheet)) {
         fprintf(fp, "<xsl:stylesheet %s=\"%s\" version=\"%s\">\n", 
                  lGetString(elem, XMLS_Name),
                  lGetString(elem, XMLS_Value),
                  lGetString(elem, XMLS_Version));
      }
      fprintf(fp, "<%s %s>\n", name, (is_attr?sge_dstring_get_string(&attr):""));
      lWriteListXML_(lGetList(ep, XMLH_Element), nesting_level +1, fp, ignore_cull_name); 
      fprintf(fp, "</%s>\n", name);
   }
   sge_dstring_free(&attr);
   DRETURN_VOID;
}

static lListElem *append_Attr_S(lList *attributeList, const char *name, const char *value) {
   lListElem *elem = nullptr;
   lListElem *parent = nullptr;
   if (!value)
      return parent;
   parent = lCreateElem(XMLE_Type);
   if (parent) {
      elem = lCreateElem(XMLA_Type);
      if (elem){
         lSetString(elem, XMLA_Name, name);
         lSetString(elem, XMLA_Value, value);
         lSetObject(parent, XMLE_Element, elem);
      }
      lSetBool(parent, XMLE_Print, true);
      lAppendElem(attributeList, parent);
   }
   return parent;
}

/**
 * @brief Length of the UTF-8 sequence that starts at @p s
 *
 * Checks the lead byte, the continuation bytes and the ranges UTF-8 excludes (overlong
 * forms, surrogates, code points above U+10FFFF).
 *
 * @param s the bytes, terminated by '\0'
 * @return the length of a valid sequence (2 to 4), its negative length if the sequence is
 *         valid but encodes U+FFFE or U+FFFF, which XML does not allow, 0 if @p s does not start
 *         a valid multi-byte sequence
 */
static int
xml_utf8_sequence_length(const unsigned char *s) {
   DENTER(CULL_LAYER);

   int len;
   unsigned char min = 0x80;
   unsigned char max = 0xBF;

   if (s[0] >= 0xC2 && s[0] <= 0xDF) {
      len = 2;
   } else if (s[0] >= 0xE0 && s[0] <= 0xEF) {
      len = 3;
      if (s[0] == 0xE0) {
         min = 0xA0;
      } else if (s[0] == 0xED) {
         max = 0x9F;
      }
   } else if (s[0] >= 0xF0 && s[0] <= 0xF4) {
      len = 4;
      if (s[0] == 0xF0) {
         min = 0x90;
      } else if (s[0] == 0xF4) {
         max = 0x8F;
      }
   } else {
      DRETURN(0);
   }
   if (s[1] < min || s[1] > max) {
      DRETURN(0);
   }
   for (int i = 2; i < len; i++) {
      if (s[i] < 0x80 || s[i] > 0xBF) {
         DRETURN(0);
      }
   }
   if (len == 3 && s[0] == 0xEF && s[1] == 0xBF && (s[2] == 0xBE || s[2] == 0xBF)) {
      DRETURN(-len);
   }
   DRETURN(len);
}

/**
 * @brief Append @p string to @p target as XML text
 *
 * '<', '>', '&', '\'' and '"' become &lt;, &gt;, &amp;, &apos; and &quot;.
 * '<' used to be written as "%lt;" (fixed with CS-1980).
 *
 * Bytes XML does not allow are replaced, so that the output stays well-formed (CS-3416):
 * - a byte that is not part of a valid UTF-8 sequence becomes the character reference of the
 *   character with the value of the byte, e.g. 0xFF becomes &#xFF;
 * - a control character other than tab, newline and carriage return, and U+FFFE and U+FFFF,
 *   become the replacement character &#xFFFD;, XML cannot represent them at all
 *
 * Valid UTF-8 text without these characters is appended unchanged.
 *
 * @param string the text to escape
 * @param target the dstring to append to, must not be nullptr
 * @return true if @p string was escaped, false if it is nullptr
 */
bool escape_string(const char *string, dstring *target) {
   DENTER(CULL_LAYER);

   if (target == nullptr) {
      DPRINTF("no target string in escape_string()\n");
      ocs::TerminationManager::trigger_abort();
   }

   if (string == nullptr) {
      DRETURN(false);
   }

   const auto *s = reinterpret_cast<const unsigned char *>(string);
   size_t i = 0;
   while (s[i] != '\0') {
      const unsigned char c = s[i];
      switch (c) {
         case '<':
            sge_dstring_append(target, "&lt;");
            break;
         case '>':
            sge_dstring_append(target, "&gt;");
            break;
         case '&':
            sge_dstring_append(target, "&amp;");
            break;
         case '\'':
            sge_dstring_append(target, "&apos;");
            break;
         case '"':
            sge_dstring_append(target, "&quot;");
            break;
         default:
            if (c < 0x20) {
               if (c == '\t' || c == '\n' || c == '\r') {
                  sge_dstring_append_char(target, static_cast<char>(c));
               } else {
                  sge_dstring_append(target, "&#xFFFD;");
               }
            } else if (c < 0x80) {
               sge_dstring_append_char(target, static_cast<char>(c));
            } else {
               const int len = xml_utf8_sequence_length(s + i);
               if (len > 0) {
                  sge_dstring_nappend(target, string + i, len);
                  i += len;
                  continue;
               } else if (len < 0) {
                  sge_dstring_append(target, "&#xFFFD;");
                  i += -len;
                  continue;
               } else {
                  sge_dstring_sprintf_append(target, "&#x%02X;", c);
               }
            }
            break;
      }
      i++;
   }
   DRETURN(true);
}

