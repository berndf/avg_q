/*{{{}}}*/
/*{{{  Description*/
/*
 * interpolate_channels.cc method to add one or more channels to the data with
 * the given positions, whose values are calculated as the pointwise average of
 * the nearest surrounding channels. The surrounding channels are determined by
 * triangulating the channel positions (TriAn suite, like the laplacian method).
 * Multiple channelname x y z blocks may be given: they are processed in order,
 * ie each channel is added to the data already containing the previously
 * interpolated channels, so earlier interpolated channels can serve as
 * interpolation sources for later ones.
 *	-- Bernd Feige 2.12.2025
 */
/*}}}  */

/*{{{  #includes*/
#include "TriAn/LinkedObject.hh"
#include "TriAn/Point.hh"
#include "TriAn/Points.hh"
#include "TriAn/TPoints.hh"
#include "TriAn/Triangle.hh"
#include "TriAn/Triangls.hh"
#include "TriAn/ConvexMesh.hh"

extern "C" {
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "transform.h"
#include "array.h"
#include "bf.h"
}
/*}}}  */

/*{{{  Arguments and local storage*/
enum ARGS_ENUM {
 ARGS_ARGS=0, 
 NR_OF_ARGUMENTS
};
LOCAL transform_argument_descriptor argument_descriptors[NR_OF_ARGUMENTS]={
 {T_ARGS_TAKES_SENTENCE, "channelname1 x1 y1 z1 [channelname2 x2 y2 z2 ...]", "", ARGDESC_UNUSED, NULL},
};

struct interpolate_channels_storage {
 int nr_of_new_channels;
 char **channelnames;	/* Points into a single string block whose address is channelnames[0] */
 double *probepos;	/* 3 position values for each channelname x y z block */
};
/*}}}  */

/*{{{  interpolate_channels_init(transform_info_ptr tinfo)*/
METHODDEF void
interpolate_channels_init(transform_info_ptr tinfo) {
 struct interpolate_channels_storage *local_arg=(struct interpolate_channels_storage *)tinfo->methods->local_storage;
 transform_argument *args=tinfo->methods->arguments;
 char *innames;
 Bool havearg;
 int string_space=0, channel;
 growing_buf buf, tokenbuf;

 if (tinfo->nr_of_channels<3) {
  ERREXIT(tinfo->emethods, "interpolate_channels_init: Need at least 3 channels to interpolate from.\n");
 }
 if (tinfo->probepos==NULL) {
  ERREXIT(tinfo->emethods, "interpolate_channels_init: Channel positions missing; interpolate_channels needs them.\n");
 }

 growing_buf_init(&buf);
 growing_buf_takethis(&buf, args[ARGS_ARGS].arg.s);
 buf.delim_protector='\\';
 growing_buf_init(&tokenbuf);
 growing_buf_allocate(&tokenbuf, 0);

 /*{{{  Determine the number of channelname x y z blocks*/
 {
  int const ntokens=growing_buf_count_tokens(&buf);
  if (ntokens%4!=0) {
   ERREXIT(tinfo->emethods, "interpolate_channels_init: Need one channelname and 3 position values for each channel.\n");
  }
  local_arg->nr_of_new_channels=ntokens/4;
  if (local_arg->nr_of_new_channels==0) {
   ERREXIT(tinfo->emethods, "interpolate_channels_init: Need at least one channelname x y z argument block.\n");
  }
 }
 /*}}}  */

 /*{{{  Determine neccessary string space*/
 havearg=growing_buf_get_firsttoken(&buf,&tokenbuf);
 for (channel=0; havearg; channel++) {
  string_space+=strlen(tokenbuf.buffer_start)+1;
  growing_buf_get_nexttoken(&buf,&tokenbuf);
  growing_buf_get_nexttoken(&buf,&tokenbuf);
  growing_buf_get_nexttoken(&buf,&tokenbuf);
  havearg=growing_buf_get_nexttoken(&buf,&tokenbuf);
 }
 /*}}}  */

 /*{{{  Allocate memory*/
 if ((local_arg->channelnames=(char **)malloc(local_arg->nr_of_new_channels*sizeof(char *)))==NULL
   ||(innames=(char *)malloc(string_space))==NULL
   ||(local_arg->probepos=(double *)malloc(3*local_arg->nr_of_new_channels*sizeof(double)))==NULL) {
  ERREXIT(tinfo->emethods, "interpolate_channels_init: Can't malloc channel buffers\n");
 }
 /*}}}  */

 /*{{{  Note the names and positions*/
 havearg=growing_buf_get_firsttoken(&buf,&tokenbuf);
 for (channel=0; havearg; channel++) {
  strcpy(innames, tokenbuf.buffer_start);
  local_arg->channelnames[channel]=innames;
  innames+=strlen(innames)+1;
  growing_buf_get_nexttoken(&buf,&tokenbuf);
  local_arg->probepos[3*channel  ]=atof(tokenbuf.buffer_start);
  growing_buf_get_nexttoken(&buf,&tokenbuf);
  local_arg->probepos[3*channel+1]=atof(tokenbuf.buffer_start);
  growing_buf_get_nexttoken(&buf,&tokenbuf);
  local_arg->probepos[3*channel+2]=atof(tokenbuf.buffer_start);
  havearg=growing_buf_get_nexttoken(&buf,&tokenbuf);
 }
 /*}}}  */

 growing_buf_free(&tokenbuf);
 growing_buf_free(&buf);

 tinfo->methods->init_done=TRUE;
}
/*}}}  */

/*{{{  interpolate_channels(transform_info_ptr tinfo)*/
METHODDEF DATATYPE *
interpolate_channels(transform_info_ptr tinfo) {
 struct interpolate_channels_storage *local_arg=(struct interpolate_channels_storage *)tinfo->methods->local_storage;
 /* The tsdata found here at method entry is freed by do_queue once we return
  * a different pointer. Each argument block adds one channel to the result of
  * the previous one: the previous data block is consumed by the corresponding
  * add_channels_or_points call, so we free it after use and return the last
  * one. The tsdata must be restored to the entry value before returning, so
  * that do_queue frees the original input data exactly once. */
 DATATYPE * const entry_tsdata=tinfo->tsdata;
 DATATYPE *cur_tsdata=tinfo->tsdata;
 DATATYPE *newtsdata=NULL;
 int *idx=NULL;
 int block;

 /* nr is bounded by the number of source channels of each block, which grows
  * by one with every block, hence this maximum: */
 if ((idx=(int *)malloc((tinfo->nr_of_channels+local_arg->nr_of_new_channels)*sizeof(int)))==NULL) {
  ERREXIT(tinfo->emethods, "interpolate_channels: Error allocating index array\n");
 }

 for (block=0; block<local_arg->nr_of_new_channels; block++) {
  /* Keep a copy of the input tinfo: add_channels_or_points below updates
   * tinfo (and frees its channelnames/probepos), but we still need the old
   * dimensions and tsdata to read the input values from. */
  struct transform_info_struct old_tinfo;
  struct transform_info_struct newtinfo;
  TPoints* tp_first=NULL;
  TPoints* tp_last=NULL;
  int nr=0;
  int channel, shift, itempart, point, i;
  array indata, outdata;

  /* add_channels_or_points reads the data to be copied from tinfo->tsdata: */
  tinfo->tsdata=cur_tsdata;
  old_tinfo=*tinfo;

  /*{{{  Build a TPoints list of the channel positions, new point last*/
  for (channel=0; channel<old_tinfo.nr_of_channels; channel++) {
   TPoints* const p=new TPoints(tinfo->probepos[3*channel], tinfo->probepos[3*channel+1], tinfo->probepos[3*channel+2]);
   if (tp_first==NULL) {
    tp_first=tp_last=p;
   } else {
    tp_last=(TPoints*)tp_last->addmember(p);
    tp_last=p;
   }
  }
  TPoints* const newp=new TPoints(local_arg->probepos[3*block], local_arg->probepos[3*block+1], local_arg->probepos[3*block+2]);
  if (tp_first==NULL) {
   tp_first=tp_last=newp;
  } else {
   tp_last=(TPoints*)tp_last->addmember(newp);
   tp_last=newp;
  }
  /*}}}  */

  /*{{{  Triangulate and walk around the new point to collect the surrounding channels*/
  ConvexMesh* const cm=new ConvexMesh(tp_first);
  {
   Triangles* tr=((Triangles*)cm->tr->first())->find(newp);
   if (tr!=(Triangles*)Empty) {
    /* The ring walk is copied from laplacian.cc; the step counter protects
     * against non-terminating walks on degenerate triangulations. */
    int steps=0;
    Boundary* surrounding;
    Boundary* inboundary;

    tr->make_firstpoint(newp);
    surrounding=new Boundary(tr->p2);
    surrounding=(Boundary*)surrounding->addmember(new Boundary(tr->p3));
    while (TRUE) {
     Point* p3=tr->p3;
     Triangles* newtr=((Triangles*)cm->tr->first())->find(newp,p3);

     if (newtr!=(Triangles*)Empty && newtr==tr) {
      /* tr->next() is Empty if tr is the last triangle in the list, which
       * happens when the new point was the last one absorbed into the mesh
       * (the case for points outside the convex hull). Calling find on that
       * Empty this is undefined behaviour and crashes (the is_edge loop is
       * entered because gcc assumes this!=NULL), so guard it and end the
       * walk instead; the two channels flanking the new point, seeded into
       * surrounding before the loop, are then used for the average. */
      Triangles* const next_tr=(Triangles*)tr->next();
      newtr=(next_tr==(Triangles*)Empty)?(Triangles*)Empty:next_tr->find(newp,p3);
     }
     tr=newtr;
     if (tr==(Triangles*)Empty) break;
     tr->make_firstpoint(newp);
     if (((Boundary*)surrounding->first())->find(tr->p3)!=(Boundary*)Empty) break;
     surrounding=(Boundary*)surrounding->addmember(new Boundary(tr->p3));
     if (++steps>old_tinfo.nr_of_channels+2) {
      TRACEMS(tinfo->emethods, 0, "interpolate_channels: Neighbor search did not terminate, using the channels found so far.\n");
      break;
     }
    }

    inboundary=(Boundary*)surrounding->first();
    while (inboundary!=(Boundary*)Empty && nr<old_tinfo.nr_of_channels) {
     idx[nr++]=((TPoints*)inboundary->point())->before_members();
     inboundary=(Boundary*)inboundary->next();
    }
    ((Boundary*)surrounding->first())->delall();
   }
  }
  /*}}}  */

  if (nr==0) {
   /*{{{  Fallback: use the single nearest channel only*/
   float mindd;
   TPoints* const nearest=(TPoints*)newp->Points::nearest(newp, &mindd);
   if (nearest==(TPoints*)Empty) {
    ERREXIT(tinfo->emethods, "interpolate_channels: Can't find a nearest channel position.\n");
   }
   TRACEMS1(tinfo->emethods, 0, "interpolate_channels: No surrounding channels found, using the nearest channel %d only.\n", MSGPARM(nearest->before_members()));
   idx[nr++]=nearest->before_members();
   /*}}}  */
  }

  /*{{{  Free the triangulation*/
  if (cm->tr!=(Triangles*)Empty) ((Triangles*)cm->tr->first())->delall();
  if (cm->boundary!=(Boundary*)Empty) ((Boundary*)cm->boundary->first())->delall();
  tp_first->delall();
  /* ~ConvexMesh would delete tp, tr and boundary once more: */
  cm->tp=(TPoints*)Empty;
  cm->tr=(Triangles*)Empty;
  cm->boundary=(Boundary*)Empty;
  delete cm;
  /*}}}  */

  /*{{{  Append the new channel, initially zeroed*/
  {
   struct transform_info_struct tmptinfo= *tinfo;
   tmptinfo.nr_of_channels=1;
   tmptinfo.channelnames= (char **)&local_arg->channelnames[block];
   tmptinfo.probepos=&local_arg->probepos[3*block];
   newtsdata=add_channels_or_points(tinfo, &tmptinfo, /* channel_list= */NULL, ADD_CHANNELS, /* zero_newdata= */TRUE);
  }
  /*}}}  */
  newtinfo= *tinfo;
  newtinfo.tsdata=newtsdata;

  /*{{{  Fill the new channel with the average of the surrounding channels*/
  for (shift=0; shift<(tinfo->data_type==TIME_DATA?1:tinfo->nrofshifts); shift++) {
   tinfo_array_setshift(&old_tinfo, &indata, shift); array_transpose(&indata);
   tinfo_array_setshift(&newtinfo, &outdata, shift); array_transpose(&outdata);
   for (itempart=0; itempart<tinfo->itemsize; itempart++) {
    array_use_item(&indata, itempart);
    array_use_item(&outdata, itempart);
    for (point=0; point<outdata.nr_of_vectors; point++) {
     DATATYPE sum=0;
     indata.current_vector=outdata.current_vector=point;
     for (i=0; i<nr; i++) {
      indata.current_element=idx[i];
      sum+=READ_ELEMENT(&indata);
     }
     outdata.current_element=old_tinfo.nr_of_channels;
     WRITE_ELEMENT(&outdata, sum/nr);
    }
   }
  }
  /*}}}  */

  /* The previous data block is no longer needed once the new channel has been
   * appended and filled; the original input data is freed by do_queue after
   * we return. */
  if (block>0) free(cur_tsdata);
  cur_tsdata=newtsdata;
 }

 free(idx);
 tinfo->tsdata=entry_tsdata;
 return cur_tsdata; /* The old tsdata is freed by do_queue */
}
/*}}}  */

/*{{{  interpolate_channels_exit(transform_info_ptr tinfo)*/
METHODDEF void
interpolate_channels_exit(transform_info_ptr tinfo) {
 struct interpolate_channels_storage *local_arg=(struct interpolate_channels_storage *)tinfo->methods->local_storage;
 if (local_arg->channelnames!=NULL) {
  /* The channel names all live in one block whose address is channelnames[0]: */
  free_pointer((void **)&local_arg->channelnames[0]);
  free_pointer((void **)&local_arg->channelnames);
 }
 free_pointer((void **)&local_arg->probepos);
 local_arg->nr_of_new_channels=0;
 tinfo->methods->init_done=FALSE;
}
/*}}}  */

/*{{{  select_interpolate_channels(transform_info_ptr tinfo)*/
GLOBAL void
select_interpolate_channels(transform_info_ptr tinfo) {
 tinfo->methods->transform_init= &interpolate_channels_init;
 tinfo->methods->transform= &interpolate_channels;
 tinfo->methods->transform_exit= &interpolate_channels_exit;
 tinfo->methods->method_type=TRANSFORM_METHOD;
 tinfo->methods->method_name="interpolate_channels";
 tinfo->methods->method_description=
  "Transform method to add one or more channels with the given positions, whose\n"
  " values are calculated as the average of the nearest surrounding channels.\n"
  " The surrounding channels are determined by triangulating the channel\n"
  " positions, like the laplacian method does. Multiple channelname x y z\n"
  " blocks are processed in order, each one added to the data already\n"
  " containing the previously interpolated channels.\n";
 tinfo->methods->local_storage_size=sizeof(struct interpolate_channels_storage);
 tinfo->methods->nr_of_arguments=NR_OF_ARGUMENTS;
 tinfo->methods->argument_descriptors=argument_descriptors;
}
/*}}}  */
