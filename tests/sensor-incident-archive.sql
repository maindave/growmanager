do $$
declare w uuid; owner_user uuid; device text:='test-'||gen_random_uuid()::text; report jsonb; token text; count_before int;
begin
 select id,owner_id into w,owner_user from public.workspaces order by created_at limit 1;
 if w is null then raise exception 'Workspace required for transactional test';end if;
 perform set_config('request.jwt.claim.sub',owner_user::text,true);
 perform set_config('grow_test.device',device,true);
 report=jsonb_build_object('schemaVersion',1,'bootId',123,'uptimeMs',1000,'epoch',extract(epoch from now())::bigint,'firmware','test',
 'incidents',jsonb_build_array(jsonb_build_object('id',1,'sensor',2,'failures',1,'recovered',false,'before','[]'::jsonb)));
 perform public.save_sensor_diagnostic_report(w,device,report,now());
 perform public.save_sensor_diagnostic_report(w,device,report,now());
 assert (select count(*) from public.sensor_incident_archive where workspace_id=w and device_key=device)=1;
 report=jsonb_set(report,'{incidents,0,failures}','5');report=jsonb_set(report,'{incidents,0,recovered}','true');
 perform public.save_sensor_diagnostic_report(w,device,report,now());
 assert (select record->>'recovered' from public.sensor_incident_archive where workspace_id=w and device_key=device)='true';
 perform public.save_sensor_diagnostic_report(w,device,jsonb_set(report,'{incidents,0,recovered}','false'),now());
 assert (select record->>'recovered' from public.sensor_incident_archive where workspace_id=w and device_key=device)='true';
 report=jsonb_set(report,'{incidents}','[]');perform public.save_sensor_diagnostic_report(w,device,report,now());
 assert (select count(*) from public.sensor_incident_archive where workspace_id=w and device_key=device)=1;
 token=public.provision_sensor_diagnostics(w,device);
 perform public.ingest_sensor_diagnostic_report(w,device,token,report);
 begin perform public.ingest_sensor_diagnostic_report(w,device,repeat('0',64),report);raise exception 'Expected invalid token rejection';exception when insufficient_privilege then null;end;
 begin perform public.save_sensor_diagnostic_report(w,device,jsonb_set(report,'{bootId}','-1'),now());raise exception 'Expected invalid report rejection';exception when others then if sqlerrm<>'invalid_sensor_report' then raise;end if;end;
 assert not has_function_privilege('authenticated','public.store_sensor_diagnostic_report(uuid,text,jsonb,timestamp with time zone)','execute');
 perform set_config('request.jwt.claim.sub',gen_random_uuid()::text,true);
 begin perform public.save_sensor_diagnostic_report(w,device,report,now());raise exception 'Expected unauthorized rejection';exception when insufficient_privilege then null;end;
 begin perform public.provision_sensor_diagnostics(w,device);raise exception 'Expected unauthorized provisioning rejection';exception when insufficient_privilege then null;end;
end $$;
set local role authenticated;
do $$begin
 assert not exists(select 1 from public.sensor_incident_archive where device_key=current_setting('grow_test.device'));
 assert not exists(select 1 from public.sensor_diagnostic_reports where device_key=current_setting('grow_test.device'));
end $$;
reset role;
