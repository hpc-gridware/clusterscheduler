/*___INFO__MARK_BEGIN__*/
/*************************************************************************
 *
 *  The Contents of this file are made available subject to the terms of
 *  the Sun Industry Standards Source License Version 1.2
 *
 *  Sun Microsystems Inc., March, 2006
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
 *   Copyright: 2006 by Sun Microsystems, Inc.
 *
 *   All Rights Reserved.
 *
 *  Portions of this software are Copyright (c) 2023-2024,2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief Evaluating a resource request written as a boolean expression
 *
 * A request may be an expression over `fnmatch` patterns rather than a plain
 * value, e.g. `arch=lx*&!lx-arm64`. This is the recursive descent evaluation of
 * that grammar; the operators are `!`, `|` and `&` with parentheses.
 *
 * @see sge_eval_expression.h
 */

#include <cstdio>
#include <cstring>
#include <strings.h>
#include <fnmatch.h>
#include <cctype>

#include "uti/sge_hostname.h"
#include "uti/sge_log.h"
#include "uti/sge_rmon_macros.h"
#include "uti/ocs_Pattern.h"

#include "sgeobj/sge_answer.h"
#include "sgeobj/sge_eval_expression.h"

#include "ocs_CEntry.h"
#include "sgeobj/msg_sgeobjlib.h"

/**
 * @brief The state of one expression evaluation
 *
 * A resource request may be an expression rather than a plain value, e.g.
 * `arch=lx*|sol*`. This carries everything the recursive descent evaluation
 * needs: what is being compared, where in the expression it currently is, and
 * where errors go.
 */
typedef struct _s_token {
   ocs::CEntry::Type type; ///< resource type, how to be compared
   const char *value;   ///< Pointer to tested value
   const char *expr;    ///< Pointer to tested expression
   const char *s;       ///< Index pointer to expression
         char *pattern; ///< regular expression subpattern
   bool has_patterns;   ///< whether the pattern really contains wildcards, so the cheap compare can be used
   int  tt;             ///< Type of token
   int  et;             ///< Expected Token type
   ocs::tom::ListPtr<ocs::tom::AN> *answer_list; ///< Answer list, or nullptr
} s_token;


/* Private function deffinitions */
static int OrExpression(s_token *, bool);
static int AndExpression(s_token *, bool);
static int SimpleExpression(s_token *, bool);
static void NextToken(s_token *, bool);
static int Error(s_token *, int);
static int ParseTerminal(s_token *, bool);
static void ParseNonTerminal(s_token *, bool);
static int indexOfTerminal(const char );
static bool is_pattern(const char );
static int MatchPattern(s_token *, bool);
static void uncaseValue(s_token *,char *);

/// The tokens a resource expression is made of
enum { T_NOT,/**< the `!` operator */T_OR,/**< the `|` operator */T_AND,/**< the `&` operator */T_BRACEOPEN,/**< an opening parenthesis */T_BRACECLOSE,/**< a closing parenthesis */T_END,/**< the end of the expression */T_EXP,/**< a pattern to match against the value */T_ERROR/**< not a token; the expression could not be tokenized */};

/**
 * @brief The token ids the terminal symbols stand for
 *
 * @warning The order has to match #tTypes; the two are indexed together.
 */
const int eTypes[] = {T_NOT, T_OR, T_AND, T_BRACEOPEN, T_BRACECLOSE, T_END};
/// How each token is written, for error messages; see #eTypes for the order
const char *tTypes[] = { "!<pattern>", "|<pattern>", "&<pattern>", "(", ")", "<end>",
"<pattern>", "<error>" };

/** @brief Evaluate a boolean expression with fnmatch patterns.
 *
 * The expression can contain those characters recognized by ocs::is_expression()
 *
 * The function will return 0 if the expression evaluates to true, 1 if it evaluates to false,
 * and -1 in case of an error (e.g., syntax error, null values, etc.).
 *
 * @param type The type of resource being evaluated (e.g., TYPE_CSTR, TYPE_HOST).
 * @param expr The expression string to be evaluated.
 * @param value The value string to be compared against the expression.
 * @param answer_list An optional list to which error messages can be added.
 * @param use_is_expression A flag indicating whether to use the is_expression argument to determine if the expr contains patterns.
 * @param is_expression A flag indicating whether the expression is already known to contain patterns (if use_is_expression is true).
 * @return int The result of the evaluation: 0 if true, 1 if false, -1 if error.
 */
int 
sge_eval_expression(const ocs::CEntry::Type type, const char *expr, const char *value,
                    ocs::tom::ListPtr<ocs::tom::AN> *answer_list,
                    const bool use_is_expression, const bool is_expression) {
   DENTER(BASIS_LAYER);
   int match;
   char pattern_buf[MAX_STRING_SIZE], value_buf[MAX_STRING_SIZE];

   /* Null values are supported in str_cmp_null way */
   if (expr==nullptr && value!=nullptr) {
      DRETURN(-1);
   }              
   if (expr!=nullptr && value==nullptr) {
      DRETURN(1);
   }
   if (expr == nullptr && value == nullptr) {
      DRETURN(0);
   }

   /* To long arguments */
   if (strlen(value) >= MAX_STRING_SIZE) {
      answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR,
                              MSG_EVAL_EXPRESSION_LONG_VALUE, MAX_STRING_SIZE);
      ERROR(MSG_EVAL_EXPRESSION_LONG_VALUE, MAX_STRING_SIZE);
      DRETURN(-1);
   }
   if (strlen(expr) >= MAX_STRING_SIZE) {
      answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR,
                              MSG_EVAL_EXPRESSION_LONG_EXPRESSION, MAX_STRING_SIZE);
      ERROR(MSG_EVAL_EXPRESSION_LONG_EXPRESSION, MAX_STRING_SIZE);
      DRETURN(-1);
   }   
  
   { 
	   s_token token;             /* The main token structure */
	   token.value=value;         /* the copybuffer will be on demand */
	   token.expr=expr;           /* copy per partes to pattern_buf */
	   token.pattern=pattern_buf;
	   token.s=expr;              /* Set the index. */
	   token.tt=T_END;            /* Type of token */
	   token.et=T_EXP;            /* Type of expected token */
	   token.type=type;
	   token.answer_list=answer_list;
	   token.has_patterns = use_is_expression ? is_expression : ocs::is_expression(expr);

	   if (token.has_patterns){
	      uncaseValue(&token,value_buf);   /* Check the value needs to be lowered */
	      match = OrExpression(&token, false);
	      /*
	       * after the expression has been evaluated
	       * the input stream must be empty
	       * and the token must be T_END
	       */
	      if (token.tt != T_END) {
            match=Error(&token, T_END);
	      } else if (token.s[0] != '\0') { /*Something is missing? */
            match=Error(&token, token.et);
	      }
	   } else {
         token.pattern=(char *) token.expr;
         match = MatchPattern(&token, false);
	   }
   }

   DRETURN(match);
}

/*-----------------------------------------------------------
 * NextTok[0]en
 *    set "s" to next token
 *    set "token" to T_NOT, T_AND, T_OR, T_BRACEOPEN, T_BRACECLOSE, T_EXP
 *    set "s" to nullptr and "token" to T_END of string is completely read
 *-----------------------------------------------------------*/
static void NextToken(s_token *token_p, bool skip) {
   token_p->et=token_p->tt;
   
   while (token_p->s[0] == ' ') token_p->s++; /*skip white chars */
   
   if (token_p->s == nullptr ) return;    /* Should not happen */
   if (token_p->tt==T_ERROR) return;   /*Previous error */
   
   if (token_p->s[0] == '\0' ) {       /* At the end of expression */
      token_p->tt = T_END;
      return;
   }
   if (!ParseTerminal(token_p, skip)){
      ParseNonTerminal(token_p, skip);
   }
}


/*-----------------------------------------------------------
 * ParseTerminal
 * return 1 .. isTeminal, 0..isNonTerminal
 *-----------------------------------------------------------*/
static int ParseTerminal(s_token *token_p, bool skip) {
   int index;
   if ((index=indexOfTerminal(token_p->s[0]))!=-1){
      token_p->tt=eTypes[index]; /*The order is same as enum */
      token_p->s++; /*Move pointer after terminal */
      return 1;
   }
   return 0;
}
/*-----------------------------------------------------------
 * ParseNonTerminal
 * Cat the pattern on next terminal and
 * move the s pointer together and stop on next terminal
 *-----------------------------------------------------------*/
static void ParseNonTerminal(s_token *token_p, bool skip) {
   char *index;
   token_p->tt = T_EXP;
   if (!skip) { /* expression is not in skip mode */
      token_p->has_patterns=false; /* the pattern detected */
      index = token_p->pattern; /* skip first test, allready tested */
      while (index==token_p->pattern || indexOfTerminal(token_p->s[0])==-1) {
         if (!token_p->has_patterns && is_pattern(token_p->s[0])) {
            token_p->has_patterns=true; /* the pattern detected */
         }
         switch (token_p->type){
            case ocs::CEntry::Type::CSTR:
            case ocs::CEntry::Type::HOST:
               index[0]=tolower(token_p->s[0]);
               break;
            default:
               index[0]=token_p->s[0];
         }
         
         index++;
         token_p->s++;
      }
      index[0]='\0'; /*terminate pattern copy */
   } else {
      while (indexOfTerminal(token_p->s[0])==-1) {
         token_p->s++;
      }
   }
}

/*-----------------------------------------------------------
 * indexOfTerminal
 *    return index of terminal, -1 if it is not terminal
 *-----------------------------------------------------------*/
static int indexOfTerminal(const char c) {
   switch (c) {
      case '!': return 0;
      case '|': return 1;
      case '&': return 2;
      case '(': return 3;
      case ')': return 4;
      case ' ': return 5;
      case '\0': return 5;
   }
   return -1;
}

/*-----------------------------------------------------------
 * is_pattern
 *    return bool is there is an pattern sign
 *-----------------------------------------------------------*/
static bool is_pattern(const char c) {
   switch (c) {
      case '*':
      case '?':
      case '[':
      case ']':
         return true;
   }
   return false;
}
/**
 * @brief Report a parse error of the expression once, into the answer list and the log
 *
 * @param token_p the parser state; marked as being in error, so that a second call reports nothing
 * @param expected the token type that was expected
 * @return -1, a negative value marks the error
 */
static int Error(s_token *token_p, int expected) {
   DENTER(BASIS_LAYER);
   if (token_p->tt!=T_ERROR){
      answer_list_add_sprintf(token_p->answer_list, STATUS_ESYNTAX,
                              ANSWER_QUALITY_ERROR, MSG_EVAL_EXPRESSION_PARSE_ERROR,
                              token_p->s - token_p->expr , token_p->expr);
      ERROR(MSG_EVAL_EXPRESSION_PARSE_ERROR, (int)(token_p->s - token_p->expr) , token_p->expr);
      token_p->et=expected;
      token_p->tt=T_ERROR;
   }
   DRETURN((-1)); /*negative return value is error index */
}

/*----------------------------------------------------------
 * OrExpression
 * Evaluate an OR expression
 * same input/output parameters as for Expression()
 *----------------------------------------------------------*/
static int OrExpression(s_token *token_p, bool skip) {
   int match;
   
   NextToken(token_p, skip);
   match = AndExpression(token_p, skip);
   while (token_p->tt == T_OR) {
      NextToken(token_p, skip); /* Negative logic 0=true,  or is and */
      if (match==0) {
         AndExpression(token_p, true); /* skip other for true */
      } else {
         match = AndExpression(token_p, skip);
      }
   }
   return match;
}

/*----------------------------------------------------------
 * AndExpression
 * Evaluate an AND expression
 *----------------------------------------------------------*/
static int AndExpression(s_token *token_p, bool skip) {
   int match;
   
   match = SimpleExpression(token_p, skip);
   while (token_p->tt == T_AND) {
      NextToken(token_p, skip); /* Negative logic 0=true,  or is and */
      if (match!=0) {
         SimpleExpression(token_p, true); /* skip other for false */
      } else {
         match = SimpleExpression(token_p, skip);
      }
   }
   return match;
}

/*----------------------------------------------------------
 * SimpleExpression
 *    Evalute a simple expression
 *    this can be a "expression"
 *         1) we can match with fnmatch()
 *         2) !expression
 *         3) (exp)
 *----------------------------------------------------------*/
static int SimpleExpression(s_token *token_p, bool skip) {
   int match;
   if (token_p->tt==T_ERROR) {
      match = -1;
   } else if (token_p->tt == T_BRACEOPEN) {
      match = OrExpression(token_p, skip);
      if (token_p->tt != T_BRACECLOSE) {
         match = Error(token_p, T_BRACECLOSE); /*Indicate what I need? */
         return match;
      }
      NextToken(token_p, skip);
   } else if (token_p->tt == T_EXP)  {
      match=MatchPattern(token_p, skip);
      NextToken(token_p, skip);
   } else if (token_p->tt == T_NOT) {
      NextToken(token_p, skip);
      match = SimpleExpression(token_p, skip);
      match = !match;
   } else {
      match = Error(token_p, token_p->et);
   }
   return match;
}

/*----------------------------------------------------------
 * MatchPattern
 *    Evalute a pattern expression
 *    RETURNS match depend on type of resource
 *----------------------------------------------------------*/
static int MatchPattern(s_token *token_p, bool skip) {
   int match;
   /*printf("Match pattern %i: '%s'=='%s'\n", skip,token_p->pattern, token_p->value); */
   if (skip) {
      return -1;
   }
   if (token_p->pattern==nullptr){
      return -1;
   }
   if (token_p->has_patterns ){
      switch(token_p->type){
         case ocs::CEntry::Type::STR:
         case ocs::CEntry::Type::CSTR:
         case ocs::CEntry::Type::RESTR: match = fnmatch(token_p->pattern, token_p->value, 0);
         break;
         case ocs::CEntry::Type::HOST:  match = sge_hostmatch(token_p->pattern, token_p->value);
         break;
         default: match = -1;
      }
   } else { /* optimized for non pattern stuff */
      switch(token_p->type){
         case ocs::CEntry::Type::STR:
         case ocs::CEntry::Type::RESTR:
            match = strcmp(token_p->pattern, token_p->value);
            break;
         case ocs::CEntry::Type::CSTR:
            match = strcasecmp(token_p->pattern, token_p->value);
            break;
         case ocs::CEntry::Type::HOST:
            match = sge_hostcmp(token_p->pattern, token_p->value);
            break;
         default: match = -1;
      }
   }
   return ((match==0) ? 0 : 1);
}

/*----------------------------------------------------------
 * uncaseValue
 *    Change token_p->value to case lowered value stored in buffer
 *----------------------------------------------------------*/
static void uncaseValue(s_token *token_p, char *value_buf) {
   switch (token_p->type){
      case ocs::CEntry::Type::CSTR:
      case ocs::CEntry::Type::HOST:
         int i;
         for (i = 0; token_p->value[i] != '\0' && i < MAX_STRING_SIZE; i++) {
            value_buf[i]=tolower(token_p->value[i]);
         }
         value_buf[i]='\0'; /*Terminate string */
         token_p->value=value_buf; /* Set up the buffer */
         break;
      default:
         break;
   }
}
