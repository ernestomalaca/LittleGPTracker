#include "UIIntVarField.h"


#include "UIIntVarField.h"
#include "UIFramework/Interfaces/I_GUIGraphics.h"
#include "System/Console/Trace.h"
#include <string.h>
#include <stdio.h>
#include "Application/AppWindow.h"

#define abs(x) (x<0?-x:x)

UIIntVarField::UIIntVarField(
  GUIPoint &position,
  Variable &v,
  const char *format,
  int min,
  int max,
  int xOffset,
  int yOffset,
  int displayOffset)
:UIField(position)
,src_(v) 
{
	format_=format ;
	min_=min ;
	max_=max ;
	xOffset_=xOffset ;
	yOffset_=yOffset ;
  displayOffset_ = displayOffset;
	drawnLen_ = 0 ;
	order_ = 0 ;
	orderCount_ = 0 ;
} ;

void UIIntVarField::Draw(GUIWindow &w,int offset) {

	GUITextProperties props ;
	GUIPoint position=GetPosition() ;
	position._y+=offset ;

	if (focus_) {
		((AppWindow&)w).SetColor(CD_HILITE2) ;
		props.invert_=true ;
	} else {
		((AppWindow&)w).SetColor(CD_NORMAL) ;
	}
	Variable::Type type=src_.GetType() ;
	char buffer[80] ;
	switch (type) {
		case Variable::INT:
			{
			int ivalue=src_.GetInt()+displayOffset_ ;
			sprintf(buffer,format_,ivalue,ivalue) ;
			}
			break ;
		case Variable::CHAR_LIST:
		case Variable::BOOL:
			{
			const char *cvalue=src_.GetString() ;
			sprintf(buffer,format_,cvalue) ;
			}
			break ;

		default:
			strcpy(buffer,"++wtf++");
	}
	drawnLen_=int(strlen(buffer)) ;
	w.DrawString(buffer,position,props) ;
} ;

void UIIntVarField::Text(char *buffer, int size) {
	char tmp[128] ;
	switch (src_.GetType()) {
		case Variable::INT: {
			int ivalue=src_.GetInt()+displayOffset_ ;
			snprintf(tmp,sizeof(tmp),format_,ivalue,ivalue) ;
			break ;
		}
		case Variable::CHAR_LIST:
		case Variable::BOOL:
			snprintf(tmp,sizeof(tmp),format_,src_.GetString()) ;
			break ;
		default:
			tmp[0]=0 ;
	}
	snprintf(buffer,size,"%s",tmp) ;
}

void UIIntVarField::ProcessArrow(unsigned short mask) {
	int value=src_.GetInt() ;
	if (order_ && orderCount_>0) {
		int at=0 ;
		for (int i=0;i<orderCount_;i++) if (order_[i]==value) { at=i ; break ; }
		if (mask==EPBM_UP || mask==EPBM_RIGHT) at++ ;
		if (mask==EPBM_DOWN || mask==EPBM_LEFT) at-- ;
		if (at<0) at=0 ;
		if (at>=orderCount_) at=orderCount_-1 ;
		src_.SetInt(order_[at]) ;
		return ;
	}

	switch(mask) {
		case EPBM_UP:
			value+=yOffset_ ;
			break ;
		case EPBM_DOWN:
			value-=yOffset_ ;
			break ;
		case EPBM_LEFT:
			value-=xOffset_ ;
			break ;
  		case EPBM_RIGHT:
			value+=xOffset_ ;
			break ;
	} ;
	if (value<min_) {
		value=min_ ;
	} ;
	if (value>max_) {
		value=max_ ;
	}
	
	src_.SetInt(value) ;
} ;

FourCC UIIntVarField::GetVariableID() {
    return src_.GetID() ;
} ;

Variable &UIIntVarField::GetVariable() {
	return src_ ;
} ;
