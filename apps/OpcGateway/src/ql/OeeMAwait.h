#pragma once
#include <jde/ql/Batch.h>
#include <jde/ql/IQLAwaitExe.h>

namespace Jde::Opc::Gateway{
	//Every edit of OEE's tables (opcGateway-meta.jsonnet, docs/oee/spec.md *Machines*, *Reasons and codings*, *Authorization*),
	//routed here by Gateway::CustomMutation, and HubQL's, ahead of HistGroupMAwait:  it also claims a hist_groups delete or purge
	//while a machine holds the group, and a hist_group_nodes purge while a signal names the member, and refuses them before the
	//historian's await runs its live side ahead of the statement, which would take the group from the historian, and the
	//machine's subscription with it, before the foreign key failed.  Those it decides from OeeHost's rows in memory, since Test
	//is synchronous and reads none;  a group's delete keyed by its slug is claimed while any machine stands, and handed to
	//HistGroupMAwait once its row shows no machine over it.
	//In order:  a generic mutation of oee_stops, oee_intervals or oee_codings refused whatever the caller's rights, since the
	//engine writes the first two and codeOee and uncodeOee the third;  the table's rights;  the row's checks, libs/oee's rules
	//on the machine and its signals as the mutation would leave them, a signal set left empty passing, a signal's member in
	//the machine's group, a calendar the client's cache holds, a reason's code unique and its purge refused while a coding
	//names it;  the stock op;  and the live side (OeeHost).  A machine's purge runs its live side first, for its rows go
	//before the statement.  createOeeMachine takes `from`, a time of no column, where the engine starts:  now when absent, and
	//never after it.  A signal's create or update answers `warnings`, a list:  a counter whose member has a deviation band,
	//and a member whose MinTimeInterval is past `settle`.  Every refusal is a BadRequest;  a row that isn't there is NotFound.
	//A signal's update that changes its `running` or `ratePeriod`, and a machine's that changes its `idleTimeout`, the engine's
	//inputs, answer `recompute: true` with a warning that says so:  the rows written before it were made with the old one.
	//The lines' two tables (spec *Lines*) are held to libs/oee's rules over the host's graph as the mutation would leave it:  a
	//line's level one of the four, and on an update no higher than a line it is a member of, nor lower than a member line's;  a
	//member a machine or a line, one of the two, that exists and isn't the line's member already, which makes no line reach
	//itself or a machine by two paths, and whose level is no higher than its line's.  A member is created, re-sorted and purged:
	//it has no deleted, and its keys aren't updateable.  A line's purge takes its memberships both ways, its proc's, and a
	//machine's takes its own.  After each, OeeHost reads both tables again, under one lock with the checks and the write.
	//The floor's two tables (docs/demo/spec.md *The floor*) are held to libs/oee's floor rules under the same lock, over the host's
	//graph and the floor's rows read here:  a floor on a line that exists, isn't deleted and has none, its width, height and grid
	//above zero, and a resize that leaves every shape inside;  a new shape whose kind is one of the six, a Machine's machine one the
	//floor's line reaches through lines that stand and a Line's line one it reaches other than itself, neither deleted, each once
	//on the floor, neither key on a fixture, the points its kind takes, every one on or inside the floor.  Neither has a deleted:  a
	//floor's purge takes its shapes, its line's takes the floor, and a machine's or a line's takes the shapes that name it, each
	//proc's;  a deleted machine keeps its shape, and so does one its floor's line no longer reaches, after a member's purge.  A
	//shape's kind and keys aren't updateable, so an update holds its points alone, to its kind and the floor.  No live side.
	//These two alone join a request of several mutations, which land together or not at all (QL::Batch, #666), the editor's
	//Save:  the lock is then the request's, held to its commit or rollback, and the floor's rows are read and written through
	//its transaction, so each mutation is checked against what the ones before it wrote.  One sent alone is a batch of its own.
	//Every other mutation here has a live side or reads the host's rows, which a rollback would not take back, and is refused in
	//such a request.
	//Each write of a floor's size or of a shape puts the floor's `version` up with it, and any of the two tables' mutations but a
	//floor's create takes `floorVersion`, an argument of no column, the version as the caller read it:  a floor written since is
	//refused, a 409.  A request names it on its first mutation, the later ones finding the version that one left.
	//recomputeOee( machine, start, end ){ machine start end }, a system mutation registered by its whole name (spec *The
	//engine*, *Authorization*):  the machine's rows over the span made again from the group's history (OeeHost::Recompute),
	//for the caller with Update on oee_machines and Read on the machine's group through HistHost::Gate.  It answers once the
	//rebuild is queued, not done.
	//codeOee( machine, start, end, reason, comment ){ id start end reason{ id name category } comment userName time } and
	//uncodeOee( id ){ id }, system mutations too (spec *Reasons and codings*, *Authorization*), so only a POST or the socket runs
	//them:  an operator's reason over a range of the machine's time, and its removal.  codeOee needs Update on oee_codings and
	//uncodeOee Delete, the table's, which an unenforced resource passes (*Open questions* #7), each with Read on the machine's
	//group through HistHost::Gate.  A machine's codings do not overlap:  one that would is refused, but for the coding at the
	//same start, which is replaced, checked against the others as an insert is.  The reason is one that isn't deleted, and the
	//row's identity, name and time are the caller's and now, never an argument's.
	struct OeeMAwait final : QL::IQLTableMutationExe{
		using base = QL::IQLTableMutationExe;
		static constexpr sv RecomputeCommand{ "recomputeOee" }, CodeCommand{ "codeOee" }, UncodeCommand{ "uncodeOee" };
		OeeMAwait( QL::MutationQL&& m, QL::Creds creds, SRCE )ι:base{ move(m), move(creds), sl }{}
		OeeMAwait( QL::MutationQL&& m, QL::Creds creds, sp<QL::Batch> batch, SL sl )ι:base{ move(m), move(creds), sl }, _batch{ move(batch) }{}
		Ω IsApplicable( const QL::MutationQL& m )ι->bool;
		Ω Test( QL::MutationQL& m, QL::Creds executer, SL sl )->up<TAwait<jvalue>>;
		Ω TestBatch( QL::MutationQL& m, QL::Creds executer, sp<QL::Batch> batch, SL sl )->up<TAwait<jvalue>>;//a floor's or a shape's, one of a request's several.
	private:
		α Suspend()ι->void override;
		α Query()ι->TAwait<jvalue>::Task override;
		α QueryAlone()ι->TAwait<jvalue>::Task;//a floor's or a shape's that is no request's of several:  this again, in a batch of its own.
		α LockFloor()ι->AnyVoidTask;
		sp<QL::Batch> _batch;//a floor's or a shape's mutation has one while Query runs.
	};
}