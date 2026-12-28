// The account popup, shared by the main menu and the in-game menu.  Closing it opens the menu it came from again:
// opening a popup takes the focus from the menu behind it, and closing it does not give it back.
menuDef {
	name				ACCT_NAME
	visible				0
	fullscreen			0
	rect				160 120 320 250
	focusColor			1 .75 0 1
	style				1
	border				1
	popup
	onESC				{ close ACCT_NAME ; open ACCT_BACK }

	itemDef
	{
		name			window
		group			grpControlbutton
		rect			0 0 320 250
		style			WINDOW_STYLE_FILLED
		border			1
		bordercolor		.5 .5 .5 .5
		forecolor		1 1 1 1
		backcolor		.1 .1 .1 1
		visible			1
		decoration
	}

	itemDef
	{
		name			window2
		group			grpControlbutton
		rect			2 2 316 20
		style			WINDOW_STYLE_FILLED
		border			1
		bordercolor		.1 .1 .1 .2
		forecolor		1 1 1 1
		backcolor		.3 0.5 0.2 0.5
		visible			1
		decoration
	}

	itemDef {
		name			window_title
		text			"S4NDMoD Account"
		style			0
		decoration
		textscale		.3
		rect			1 4 318 20
		textalign		1
		textalignx		159
		textaligny		16
		forecolor		1 1 1 1
		visible			1
	}

	itemDef {
		name			intro
		text			"Link this player to your s4ndmod.com account to put your stats and demos on it."
		type			ITEM_TYPE_TEXT
		textfont		UI_FONT_NORMAL
		textscale		.22
		rect			14 30 292 30
		autowrapped
		textalign		ITEM_ALIGN_LEFT
		textalignx		0
		textaligny		10
		forecolor		.9 .9 .9 1
		visible			1
		decoration
	}

	itemDef {
		name			who
		cvar			"ui_acctLine"
		type			ITEM_TYPE_TEXT
		textfont		UI_FONT_NORMAL
		textscale		.22
		rect			14 64 292 14
		autowrapped
		textalign		ITEM_ALIGN_LEFT
		textalignx		0
		textaligny		10
		forecolor		1 .85 .4 1
		visible			1
		decoration
	}

	itemDef {
		name			signinbtn
		text			"Sign in / link this player"
		type			ITEM_TYPE_BUTTON
		textfont		UI_FONT_NORMAL
		textscale		GLOBAL_TEXTSCALE1
		style			WINDOW_STYLE_FILLED
		border			1
		bordercolor		.1 .1 .1 .25
		rect			60 82 200 16
		textalign		1
		textalignx		100
		textaligny		12
		backcolor		.3 .5 .2 .3
		forecolor		1 1 1 1
		visible			1
		action			{ play "sound/misc/nomenu.wav" ; exec "accountlogin" }
		mouseEnter		{ setitemcolor signinbtn backcolor .1 .2 .37 1 }
		mouseExit		{ setitemcolor signinbtn backcolor .3 .5 .2 .3 }
	}

	itemDef {
		name			steps
		text			"Your browser opens the site. Sign in or make an account, approve the request, and this player is linked to it. The game never sees your password."
		type			ITEM_TYPE_TEXT
		textfont		UI_FONT_NORMAL
		textscale		.22
		rect			14 106 292 46
		autowrapped
		textalign		ITEM_ALIGN_LEFT
		textalignx		0
		textaligny		10
		forecolor		.9 .9 .9 1
		visible			1
		decoration
	}

	itemDef {
		name			statsbtn
		text			"My stats on s4ndmod.com"
		type			ITEM_TYPE_BUTTON
		textfont		UI_FONT_NORMAL
		textscale		GLOBAL_TEXTSCALE1
		style			WINDOW_STYLE_FILLED
		border			1
		bordercolor		.1 .1 .1 .25
		rect			60 156 200 16
		textalign		1
		textalignx		100
		textaligny		12
		backcolor		.3 .5 .2 .3
		forecolor		1 1 1 1
		visible			1
		action			{ play "sound/misc/nomenu.wav" ; exec "openstats" }
		mouseEnter		{ setitemcolor statsbtn backcolor .1 .2 .37 1 }
		mouseExit		{ setitemcolor statsbtn backcolor .3 .5 .2 .3 }
	}

	itemDef {
		name			closebtn
		text			"Close"
		type			ITEM_TYPE_BUTTON
		textfont		UI_FONT_NORMAL
		textscale		GLOBAL_TEXTSCALE1
		style			WINDOW_STYLE_FILLED
		border			1
		bordercolor		.1 .1 .1 .25
		rect			115 178 90 16
		textalign		1
		textalignx		45
		textaligny		12
		backcolor		.3 .5 .2 .3
		forecolor		1 1 1 1
		visible			1
		action			{ play "sound/misc/nomenu.wav" ; close ACCT_NAME ; open ACCT_BACK }
		mouseEnter		{ setitemcolor closebtn backcolor .1 .2 .37 1 }
		mouseExit		{ setitemcolor closebtn backcolor .3 .5 .2 .3 }
	}

	itemDef {
		name			status
		cvar			"ui_acctStatus"
		type			ITEM_TYPE_TEXT
		textfont		UI_FONT_NORMAL
		textscale		.22
		rect			14 204 292 40
		autowrapped
		textalign		ITEM_ALIGN_LEFT
		textalignx		0
		textaligny		10
		forecolor		1 .85 .4 1
		visible			1
		decoration
	}

}
