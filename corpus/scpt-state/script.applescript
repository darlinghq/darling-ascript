property p : 0
script s
	property q : 1
	on hi()
		return q
	end hi
end script
set old to p
set p to s
return old
