import { Component, input } from '@angular/core';
import { MatButton } from '@angular/material/button';
import { MatIcon } from '@angular/material/icon';
import { MatTooltip } from '@angular/material/tooltip';
import type { DetailPage } from '../detail-page';

//The Save/Cancel/Delete row under a record's tabs, driving the DetailPage it sits on - the page passes itself.  What a page
//adds between Cancel and the trash can (client-detail's Test Connection) is projected.  A refusal greys its button with the
//reason, the right the caller lacks (a flow's page, #760), and keeps it disabledInteractive, so the reason shows on hover and focus.
@Component({
	selector: 'detail-actions',
	templateUrl: './detail-actions.html',
	styleUrl: './detail-actions.scss',
	imports: [MatButton, MatIcon, MatTooltip]
})
export class DetailActions{
	page = input.required<DetailPage<any>>();//any:  the row reads nothing of the record
	canPurge = input<boolean>( true );//false where the table has no purge mutation (users)
	saveRefusal = input<string>();
	deleteRefusal = input<string>();//Delete's, and Restore's
	purgeRefusal = input<string>();
	//disabledInteractive:  the disabled button still takes clicks
	onSave():void{
		if( !this.saveRefusal() && this.page().isChanged() )
			this.page().onSubmitClick();
	}
	onDelete():void{
		if( !this.deleteRefusal() && !this.page().isNew )
			this.page().onDeleteClick();
	}
	onPurge():void{
		if( !this.purgeRefusal() )
			this.page().onPurgeClick();
	}
}